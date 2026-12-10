#include "RaycastVehicle.h"

namespace Physics
{

static const float PI_F = 3.14159265f;

#pragma region Curves
float LinearCurve::Evaluate( float x ) const
{
	if ( points.empty() ) return 1.0f;
	if ( x <= points.front().first ) return points.front().second;
	if ( x >= points.back().first ) return points.back().second;
	for ( size_t i = 1; i < points.size(); i++ )
	{
		if ( x <= points[i].first )
		{
			const auto& a = points[i - 1];
			const auto& b = points[i];
			float t = ( x - a.first ) / ( b.first - a.first );
			return a.second + ( b.second - a.second ) * t;
		}
	}
	return points.back().second;
}

float PacejkaCurve::Evaluate( float slip ) const
{
	float bs = B * slip;
	return D * sinf( C * atanf( bs - E * ( bs - atanf( bs ) ) ) );
}

float PacejkaCurve::PeakSlip( float maxSlip ) const
{
	float best = 0.0f, bestValue = 0.0f;
	for ( int i = 1; i <= 400; i++ )
	{
		float s = maxSlip * (float)i / 400.0f;
		float v = Evaluate( s );
		if ( v > bestValue ) { bestValue = v; best = s; }
	}
	return best;
}
#pragma endregion

RaycastVehicle::RaycastVehicle( const std::shared_ptr<RigidBody>& chassis, const VehicleSettings& settings ) :
	_chassis( chassis ), _settings( settings ),
	_forward( 0.0f ), _steer( 0.0f ), _brake( 0.0f ), _handBrake( 0.0f ), _throttle( 0.0f ), _brakeInput( 0.0f ),
	_gear( 1 ), _shiftTimer( 0.0f ), _clutchRelease( 1.0f ), _previousRpm( 0.0f ),
	_world( nullptr ), _listenerId( -1 ), _chassisBodyId( -1 )
{
	_wheels.resize( _settings.wheels.size() );
	if ( _settings.engine.normalizedTorque.points.empty() )
	{
		_settings.engine.normalizedTorque.AddPoint( 0.0f, 0.8f );
		_settings.engine.normalizedTorque.AddPoint( 0.66f, 1.0f );
		_settings.engine.normalizedTorque.AddPoint( 1.0f, 0.8f );
	}
	_engineOmega = _settings.engine.minRpm * 2.0f * PI_F / 60.0f;
	for ( size_t i = 0; i < _wheels.size(); i++ )
		_wheels[i].suspensionLength = _settings.wheels[i].suspensionRestLength;

	// A11 car tip: a sleeping player car can freeze on a slope.
	_chassis->SetCanSleep( false );
}

RaycastVehicle::~RaycastVehicle()
{
	Detach();
}

void RaycastVehicle::AttachToWorld( PhysicsWorld* world, int chassisBodyId )
{
	Detach();
	_world = world;
	_chassisBodyId = chassisBodyId;
	_listenerId = world->AddStepListener( [this]( float dt )
	{
		Step( dt, [this]( const v3df& from, const v3df& direction, float maxDistance, RayHit& hit )
		{
			return _world->RayCast( from, direction, maxDistance, hit, _chassisBodyId );
		} );
	} );
}

void RaycastVehicle::Detach()
{
	if ( _world && _listenerId >= 0 ) _world->RemoveStepListener( _listenerId );
	_world = nullptr;
	_listenerId = -1;
}

void RaycastVehicle::SetDriverInput( float forward, float steer, float brake, float handBrake )
{
	_forward = Clampf( forward, -1.0f, 1.0f );
	_steer = Clampf( steer, -1.0f, 1.0f );
	_brake = Clampf( brake, 0.0f, 1.0f );
	_handBrake = Clampf( handBrake, 0.0f, 1.0f );
}

void RaycastVehicle::SetGear( int gear )
{
	int top = (int)_settings.transmission.gearRatios.size();
	int bottom = -(int)_settings.transmission.reverseGearRatios.size();
	gear = gear > top ? top : ( gear < bottom ? bottom : gear );
	if ( gear != _gear )
	{
		_gear = gear;
		_shiftTimer = _settings.transmission.switchTime;
		_clutchRelease = 0.0f;
	}
}

float RaycastVehicle::GetForwardSpeed() const
{
	v3df forward = _chassis->GetBasis().Column( 2 );
	return _chassis->GetVelocity().dot( forward );
}

Xform RaycastVehicle::GetWheelTransform( int i ) const
{
	const VehicleWheelState& w = _wheels[i];
	Xform xf;
	// Local: steer about the suspension axis, then spin about the axle.
	float s = sinf( w.steerAngle ), c = cosf( w.steerAngle );
	Basis steer( c, 0.0f, s, 0.0f, 1.0f, 0.0f, -s, 0.0f, c );
	float rs = sinf( w.rotation ), rc = cosf( w.rotation );
	Basis spin( 1.0f, 0.0f, 0.0f, 0.0f, rc, -rs, 0.0f, rs, rc );
	xf.basis = _chassis->GetBasis() * steer * spin;
	xf.origin = w.hardPointWS + w.directionWS * w.suspensionLength;
	return xf;
}

// A13 step 1: one ray per wheel, straight down the suspension.
void RaycastVehicle::CastWheel( int i, const RayCastFunction& rayCast )
{
	const VehicleWheelSettings& ws = _settings.wheels[i];
	VehicleWheelState& w = _wheels[i];
	RigidBody& chassis = *_chassis;
	const Basis& basis = chassis.GetBasis();

	w.hardPointWS = chassis.GetPosition() + basis.Xform( ws.connectionPoint );
	w.directionWS = basis.Xform( v3df( 0.0f, -1.0f, 0.0f ) );
	float s = sinf( w.steerAngle ), c = cosf( w.steerAngle );
	w.axleWS = basis.Xform( v3df( c, 0.0f, -s ) );     // right of the (steered) wheel; +steer turns toward +X

	// From one radius above the hard point, so a wheel already pushed into a bump still finds the ground.
	v3df from = w.hardPointWS - w.directionWS * ws.radius;
	float maxLength = ws.suspensionRestLength + ws.suspensionTravel;
	float rayLength = ws.radius + maxLength + ws.radius;

	RayHit hit;
	w.inContact = false;
	w.ground = nullptr;
	if ( rayCast( from, w.directionWS, rayLength, hit ) )
	{
		float length = hit.distance - ws.radius - ws.radius;
		float minLength = ws.suspensionRestLength - ws.suspensionTravel;
		if ( length <= maxLength )
		{
			w.inContact = true;
			w.suspensionLength = Clampf( length, minLength, maxLength );
			w.contactPoint = hit.position;
			w.contactNormal = hit.normal;
			w.ground = hit.body;
			w.surfaceFriction = SurfaceFriction( hit.material.surface );

			float denominator = w.contactNormal.dot( w.directionWS );     // ~ -1 on flat ground
			v3df pointVelocity = chassis.GetVelocityAtPoint( w.contactPoint );
			if ( denominator >= -0.1f )
			{
				w.suspensionRelativeVelocity = 0.0f;
				w.clippedInvContactDot = 10.0f;
			}
			else
			{
				float inverse = -1.0f / denominator;
				w.suspensionRelativeVelocity = w.contactNormal.dot( pointVelocity ) * inverse;
				w.clippedInvContactDot = inverse;
			}
		}
	}

	if ( !w.inContact )
	{
		w.suspensionLength = ws.suspensionRestLength + ws.suspensionTravel;
		w.suspensionRelativeVelocity = 0.0f;
		w.contactNormal = w.directionWS * -1.0f;
		w.clippedInvContactDot = 1.0f;
	}
}

// A13 step 2 + A15.8: spring-damper times chassis mass (push only, capped), anti-roll bars on top. The result is the tyre load.
void RaycastVehicle::UpdateSuspension( float dt )
{
	float mass = _chassis->GetMass();
	(void)dt;

	for ( size_t i = 0; i < _wheels.size(); i++ )
	{
		const VehicleWheelSettings& ws = _settings.wheels[i];
		VehicleWheelState& w = _wheels[i];
		if ( !w.inContact ) { w.suspensionForce = 0.0f; continue; }

		float spring = ws.suspensionStiffness * ( ws.suspensionRestLength - w.suspensionLength ) * w.clippedInvContactDot;
		float damping = ( w.suspensionRelativeVelocity < 0.0f ? ws.dampingCompression : ws.dampingRelaxation ) * w.suspensionRelativeVelocity;
		w.suspensionForce = ( spring - damping ) * mass;
	}

	for ( const VehicleAntiRollBar& bar : _settings.antiRollBars )
	{
		if ( bar.leftWheel < 0 || bar.rightWheel < 0 ) continue;
		VehicleWheelState& left = _wheels[bar.leftWheel];
		VehicleWheelState& right = _wheels[bar.rightWheel];
		float compressionLeft = _settings.wheels[bar.leftWheel].suspensionRestLength - left.suspensionLength;
		float compressionRight = _settings.wheels[bar.rightWheel].suspensionRestLength - right.suspensionLength;
		float force = bar.stiffness * ( compressionLeft - compressionRight );
		if ( left.inContact ) left.suspensionForce += force;
		if ( right.inContact ) right.suspensionForce -= force;
	}

	for ( size_t i = 0; i < _wheels.size(); i++ )
	{
		VehicleWheelState& w = _wheels[i];
		w.suspensionForce = Clampf( w.suspensionForce, 0.0f, _settings.wheels[i].maxSuspensionForce );
	}
}

// A14.5.5: automatic gearbox; never upshifts while a driven wheel slips or is airborne, or while the revs fall.
void RaycastVehicle::UpdateTransmission( float dt, float forwardSpeed )
{
	const VehicleTransmissionSettings& t = _settings.transmission;

	if ( _shiftTimer > 0.0f )
	{
		_shiftTimer -= dt;
		_clutchRelease = 0.0f;
	}
	else if ( _clutchRelease < 1.0f )
	{
		_clutchRelease = ( std::min )( 1.0f, _clutchRelease + dt / ( std::max )( t.clutchReleaseTime, 1e-3f ) );
	}

	// Throttle / brake from the forward input; in auto mode a backward input at low speed selects reverse.
	_throttle = 0.0f;
	_brakeInput = _brake;
	if ( t.mode == TransmissionMode::Auto )
	{
		if ( _forward < 0.0f && _gear >= 0 && forwardSpeed < 1.0f ) SetGear( -1 );
		else if ( _forward > 0.0f && _gear < 0 && forwardSpeed > -1.0f ) SetGear( 1 );
		else if ( _gear == 0 && _forward != 0.0f ) SetGear( _forward > 0.0f ? 1 : -1 );
	}

	bool forwardGear = _gear > 0;
	if ( ( _forward > 0.0f && forwardGear ) || ( _forward < 0.0f && _gear < 0 ) ) _throttle = fabsf( _forward );
	else if ( _forward != 0.0f ) _brakeInput = ( std::max )( _brakeInput, fabsf( _forward ) );     // pressing against the motion brakes

	// Decide on the wheel side of the clutch (the engine may still be slipping after a change), and only once the
	// clutch has closed again, so one change finishes before the next starts.
	std::vector<float> weight, ratio;
	ComputeDriveWeights( weight, ratio );
	float shaft = 0.0f;
	for ( size_t i = 0; i < _wheels.size(); i++ ) shaft += weight[i] * ratio[i] * _wheels[i].omega;
	float rpm = fabsf( shaft ) * 60.0f / ( 2.0f * PI_F );

	if ( t.mode != TransmissionMode::Auto || _gear <= 0 || _shiftTimer > 0.0f || _clutchRelease < 1.0f ) { _previousRpm = rpm; return; }

	bool slipping = false;
	for ( const VehicleDifferentialSettings& d : _settings.differentials )
	{
		int indices[2] = { d.leftWheel, d.rightWheel };
		for ( int idx : indices )
		{
			if ( idx < 0 ) continue;
			if ( !_wheels[idx].inContact || fabsf( _wheels[idx].slipRatio ) > 0.1f ) slipping = true;
		}
	}

	// At the rev limiter it shifts even with the wheels spinning, or a wheelspinning launch would sit on the limiter.
	bool atLimiter = rpm >= _settings.engine.maxRpm * 0.97f;

	if ( rpm > t.shiftUpRpm && _gear < (int)t.gearRatios.size() && ( !slipping || atLimiter ) && ( rpm >= _previousRpm || atLimiter ) && _throttle > 0.0f )
		SetGear( _gear + 1 );
	else if ( rpm < t.shiftDownRpm && _gear > 1 )
		SetGear( _gear - 1 );

	_previousRpm = rpm;
}

// Torque split per wheel (weight) and total ratio engine -> wheel (ratio), with A14.5.2's limited-slip logic.
void RaycastVehicle::ComputeDriveWeights( std::vector<float>& weight, std::vector<float>& ratio ) const
{
	const VehicleTransmissionSettings& t = _settings.transmission;
	float gearRatio = 0.0f;
	if ( _gear > 0 ) gearRatio = t.gearRatios[_gear - 1];
	else if ( _gear < 0 ) gearRatio = t.reverseGearRatios[-_gear - 1];

	weight.assign( _wheels.size(), 0.0f );
	ratio.assign( _wheels.size(), 0.0f );

	for ( const VehicleDifferentialSettings& d : _settings.differentials )
	{
		float leftShare = 1.0f - d.leftRightSplit;
		if ( d.leftWheel >= 0 && d.rightWheel >= 0 && d.limitedSlipRatio < FLT_MAX && d.limitedSlipRatio > 1.0f )
		{
			float wl = fabsf( _wheels[d.leftWheel].omega ), wr = fabsf( _wheels[d.rightWheel].omega );
			float fast = ( std::max )( wl, wr ), slow = ( std::min )( wl, wr );
			if ( slow > 1e-3f )
			{
				float alpha = ( std::min )( ( fast / slow - 1.0f ) / ( d.limitedSlipRatio - 1.0f ), 1.0f );
				// Torque moves toward the slower wheel.
				leftShare = wl < wr ? leftShare + ( 1.0f - leftShare ) * alpha : leftShare * ( 1.0f - alpha );
			}
		}
		if ( d.leftWheel >= 0 )
		{
			weight[d.leftWheel] += d.engineTorqueRatio * ( d.rightWheel >= 0 ? leftShare : 1.0f );
			ratio[d.leftWheel] = gearRatio * d.differentialRatio;
		}
		if ( d.rightWheel >= 0 )
		{
			weight[d.rightWheel] += d.engineTorqueRatio * ( d.leftWheel >= 0 ? 1.0f - leftShare : 1.0f );
			ratio[d.rightWheel] = gearRatio * d.differentialRatio;
		}
	}
}

// Solves A x = b (n <= 16) by Gaussian elimination with partial pivoting.
static void SolveLinear( std::vector<float>& a, std::vector<float>& b, int n )
{
	for ( int col = 0; col < n; col++ )
	{
		int pivot = col;
		for ( int r = col + 1; r < n; r++ )
			if ( fabsf( a[r * n + col] ) > fabsf( a[pivot * n + col] ) ) pivot = r;
		if ( pivot != col )
		{
			for ( int k = 0; k < n; k++ ) std::swap( a[col * n + k], a[pivot * n + k] );
			std::swap( b[col], b[pivot] );
		}
		float diag = a[col * n + col];
		if ( fabsf( diag ) < 1e-12f ) continue;
		for ( int r = col + 1; r < n; r++ )
		{
			float f = a[r * n + col] / diag;
			if ( f == 0.0f ) continue;
			for ( int k = col; k < n; k++ ) a[r * n + k] -= f * a[col * n + k];
			b[r] -= f * b[col];
		}
	}
	for ( int r = n - 1; r >= 0; r-- )
	{
		float sum = b[r];
		for ( int k = r + 1; k < n; k++ ) sum -= a[r * n + k] * b[k];
		float diag = a[r * n + r];
		b[r] = fabsf( diag ) > 1e-12f ? sum / diag : 0.0f;
	}
}

// A15.2-15.5 with A14.5: per substep, slip -> Pacejka -> friction ellipse -> implicit engine/clutch/wheel solve -> brakes.
void RaycastVehicle::UpdateTyres( float dt )
{
	const size_t count = _wheels.size();
	const int substeps = ( std::max )( 1, _settings.tyreSubsteps );
	const float h = dt / (float)substeps;
	const VehicleEngineSettings& engine = _settings.engine;
	RigidBody& chassis = *_chassis;
	float mass = chassis.GetMass();

	int grounded = 0;
	for ( const VehicleWheelState& w : _wheels ) if ( w.inContact ) grounded++;

	std::vector<float> vx( count, 0.0f ), vy( count, 0.0f ), fy0( count, 0.0f ), fyBilateral( count, 0.0f ), mu( count, 0.0f );
	std::vector<float> fxSum( count, 0.0f ), fySum( count, 0.0f ), skidMin( count, 1.0f );

	// Tyre frame and lateral slip (the chassis does not move inside the substeps).
	for ( size_t i = 0; i < count; i++ )
	{
		VehicleWheelState& w = _wheels[i];
		const VehicleWheelSettings& ws = _settings.wheels[i];
		w.longitudinalForce = w.lateralForce = 0.0f;
		w.slipAngle = 0.0f;
		if ( !w.inContact ) continue;

		const v3df& n = w.contactNormal;
		v3df side = w.axleWS - n * n.dot( w.axleWS );
		side = side.normalize();
		w.sideWS = side;
		w.forwardWS = side.cross( n ).normalize();

		v3df groundVelocity = w.ground ? w.ground->GetVelocityAtPoint( w.contactPoint ) : v3df( 0.0f, 0.0f, 0.0f );
		v3df v = chassis.GetVelocityAtPoint( w.contactPoint ) - groundVelocity;
		vx[i] = v.dot( w.forwardWS );
		vy[i] = v.dot( w.sideWS );
		mu[i] = ws.grip * w.surfaceFriction;

		w.slipAngle = atan2f( vy[i], fabsf( vx[i] ) + 1e-3f );
		fy0[i] = -mu[i] * w.suspensionForce * ws.lateral.Evaluate( w.slipAngle );

		// Low-speed fix: a velocity constraint that stops the sideways sliding within the step (Godot's bilateral solve).
		float share = grounded > 0 ? mass / (float)grounded : mass;
		fyBilateral[i] = Clampf( -vy[i] * share / dt * 0.5f, -mu[i] * w.suspensionForce, mu[i] * w.suspensionForce );
		float speed = sqrtf( vx[i] * vx[i] + vy[i] * vy[i] );
		float blend = Clampf( speed / ( std::max )( _settings.lowSpeed, 1e-3f ), 0.0f, 1.0f );
		fy0[i] = fyBilateral[i] + ( fy0[i] - fyBilateral[i] ) * blend;
	}

	std::vector<float> weight, ratio;
	ComputeDriveWeights( weight, ratio );
	// Clutch: open while shifting (then released over clutchReleaseTime). In auto mode it also opens when the car rolls
	// slower than idle with no throttle (no creeping, no stalling), and slips in proportion to the throttle at launch.
	float clutch = 0.0f;
	if ( _gear != 0 )
	{
		float shaft = 0.0f;
		for ( size_t i = 0; i < count; i++ ) shaft += weight[i] * ratio[i] * _wheels[i].omega;
		float idleOmega = engine.minRpm * 2.0f * PI_F / 60.0f;
		float engagement = 1.0f;
		if ( _settings.transmission.mode == TransmissionMode::Auto && fabsf( shaft ) < idleOmega * 1.1f )
			engagement = _throttle;
		clutch = _settings.transmission.clutchStrength * _clutchRelease * engagement;
	}

	const int n = (int)count + 1;     // unknowns: engine omega, then every wheel's omega
	std::vector<float> A( (size_t)n * n ), b( n );
	std::vector<float> fxNow( count ), kNow( count );

	for ( int sub = 0; sub < substeps; sub++ )
	{
		// Longitudinal force at the current wheel speeds, and its slope d(Fx)/d(omega) for the implicit solve.
		for ( size_t i = 0; i < count; i++ )
		{
			VehicleWheelState& w = _wheels[i];
			const VehicleWheelSettings& ws = _settings.wheels[i];
			fxNow[i] = 0.0f;
			kNow[i] = 0.0f;
			if ( !w.inContact ) continue;

			float denominator = ( std::max )( fabsf( vx[i] ), _settings.lowSpeed );
			float fz = w.suspensionForce;
			auto longForce = [&]( float omega, float& lateral, float& skid ) -> float
			{
				float kappa = ( omega * ws.radius - vx[i] ) / denominator;
				float fx = mu[i] * fz * ws.longitudinal.Evaluate( kappa );
				lateral = fy0[i];
				skid = 1.0f;
				if ( _settings.frictionEllipse )
				{
					// A15.4: one grip budget shared by both directions.
					float limit = mu[i] * fz * ( std::max )( ws.longitudinal.D, ws.lateral.D );
					if ( limit > 1e-6f )
					{
						float s = sqrtf( ( fx / limit ) * ( fx / limit ) + ( lateral / limit ) * ( lateral / limit ) );
						if ( s > 1.0f ) { fx /= s; lateral /= s; skid = 1.0f / s; }
					}
				}
				return fx;
			};

			float lateral, skid, lateral2, skid2;
			float fx = longForce( w.omega, lateral, skid );
			float delta = 0.05f;
			float fx2 = longForce( w.omega + delta, lateral2, skid2 );
			fxNow[i] = fx;
			kNow[i] = ( std::max )( 0.0f, ( fx2 - fx ) / delta );     // d(Fx)/d(omega), >= 0
			w.slipRatio = ( w.omega * ws.radius - vx[i] ) / denominator;
			fySum[i] += lateral;
			skidMin[i] = ( std::min )( skidMin[i], skid );
		}

		// Implicit Euler on [engine, wheels]:
		//   engine:  Ie (we' - we)/h = T_engine - S (we' - sum_j w_j R_j wj')
		//   wheel i: Iw (wi' - wi)/h = w_i R_i S (we' - sum_j w_j R_j wj') - R (Fx_i + k_i (wi' - wi)) - T_roll
		std::fill( A.begin(), A.end(), 0.0f );
		std::fill( b.begin(), b.end(), 0.0f );

		float rpm = GetEngineRpm();
		float engineTorque = 0.0f;
		if ( rpm < engine.maxRpm )
			engineTorque = _throttle * engine.maxTorque * engine.normalizedTorque.Evaluate( rpm / engine.maxRpm );

		A[0] = engine.inertia / h + clutch;
		b[0] = engine.inertia / h * _engineOmega + engineTorque;
		for ( size_t j = 0; j < count; j++ )
			A[j + 1] -= clutch * weight[j] * ratio[j];

		for ( size_t i = 0; i < count; i++ )
		{
			const VehicleWheelSettings& ws = _settings.wheels[i];
			VehicleWheelState& w = _wheels[i];
			int row = (int)i + 1;
			float coupling = weight[i] * ratio[i] * clutch;

			A[row * n + row] += ws.inertia / h + ws.radius * kNow[i];
			A[row * n + 0] -= coupling;
			for ( size_t j = 0; j < count; j++ )
				A[row * n + (int)j + 1] += coupling * weight[j] * ratio[j];

			float rolling = w.inContact ? ws.rollingResistance * w.suspensionForce * ws.radius : 0.0f;
			rolling = w.omega > 0.0f ? rolling : ( w.omega < 0.0f ? -rolling : 0.0f );
			b[row] = ws.inertia / h * w.omega - ws.radius * fxNow[i] + ws.radius * kNow[i] * w.omega - rolling;
		}

		SolveLinear( A, b, n );

		{
			float shaft = 0.0f;
			for ( size_t j = 0; j < count; j++ ) shaft += weight[j] * ratio[j] * b[j + 1];
			float clutchTorque = clutch * ( b[0] - shaft );
			for ( size_t j = 0; j < count; j++ ) _wheels[j].driveTorque = weight[j] * ratio[j] * clutchTorque;
		}

		_engineOmega = b[0];
		_engineOmega *= ( std::max )( 0.0f, 1.0f - engine.angularDamping * h );
		float idle = engine.minRpm * 2.0f * PI_F / 60.0f;
		if ( _engineOmega < idle ) _engineOmega = idle;     // idle governor; the clutch slips below it

		for ( size_t i = 0; i < count; i++ )
		{
			const VehicleWheelSettings& ws = _settings.wheels[i];
			VehicleWheelState& w = _wheels[i];
			float newOmega = b[i + 1];

			// The force actually transmitted this substep (linearised around the old speed).
			float fx = fxNow[i] + kNow[i] * ( newOmega - w.omega );
			if ( w.inContact ) fxSum[i] += fx;

			// A14.5.6 brakes: lock the wheel if the torque can stop it within the substep.
			float brakeTorque = _brakeInput * ws.maxBrakeTorque + _handBrake * ws.maxHandBrakeTorque;
			w.brakeTorque = brakeTorque;
			w.locked = false;
			if ( brakeTorque > 0.0f )
			{
				float torqueToLock = fabsf( newOmega ) * ws.inertia / h;
				if ( brakeTorque >= torqueToLock ) { newOmega = 0.0f; w.locked = true; }
				else newOmega -= ( newOmega > 0.0f ? 1.0f : -1.0f ) * brakeTorque / ws.inertia * h;
			}

			newOmega *= ( std::max )( 0.0f, 1.0f - ws.angularDamping * h );
			w.omega = newOmega;
		}
	}

	for ( size_t i = 0; i < count; i++ )
	{
		VehicleWheelState& w = _wheels[i];
		w.skidInfo = skidMin[i];
		if ( !w.inContact ) continue;
		w.longitudinalForce = fxSum[i] / (float)substeps;
		w.lateralForce = fySum[i] / (float)substeps;
	}
}

void RaycastVehicle::Step( float dt, const RayCastFunction& rayCast )
{
	if ( dt <= 0.0f ) return;
	RigidBody& chassis = *_chassis;
	chassis.CalculateDerivedData();
	const Basis& basis = chassis.GetBasis();
	v3df up = basis.Column( 1 );
	v3df velocity = chassis.GetVelocity();
	float forwardSpeed = GetForwardSpeed();

	// Steering, with an optional counter-steer assist toward the direction of travel.
	float bodySlip = 0.0f;
	{
		v3df forward = basis.Column( 2 ), right = basis.Column( 0 );
		float vf = velocity.dot( forward ), vr = velocity.dot( right );
		if ( fabsf( vf ) > 1.0f ) bodySlip = atan2f( vr, fabsf( vf ) );
	}
	for ( size_t i = 0; i < _wheels.size(); i++ )
	{
		const VehicleWheelSettings& ws = _settings.wheels[i];
		float angle = ws.steering ? _steer * ws.maxSteerAngle : 0.0f;
		if ( ws.steering && _settings.counterSteerAssist > 0.0f )
			angle = Clampf( angle + bodySlip * _settings.counterSteerAssist, -ws.maxSteerAngle, ws.maxSteerAngle );
		_wheels[i].steerAngle = angle;
	}

	// 1. rays -> suspension length, contact frame
	for ( size_t i = 0; i < _wheels.size(); i++ ) CastWheel( (int)i, rayCast );

	// 2. suspension forces = tyre loads
	UpdateSuspension( dt );

	// 3. gearbox, then tyres + wheel spin + drivetrain
	UpdateTransmission( dt, forwardSpeed );
	UpdateTyres( dt );

	// 4. impulses on the chassis at the contact points
	v3df com = chassis.GetCenterOfMass();
	for ( size_t i = 0; i < _wheels.size(); i++ )
	{
		const VehicleWheelSettings& ws = _settings.wheels[i];
		VehicleWheelState& w = _wheels[i];

		w.rotation += w.omega * dt;
		if ( !w.inContact ) continue;

		// suspension, along the contact normal
		chassis.ApplyImpulseAtPoint( w.contactNormal * ( w.suspensionForce * dt ), w.contactPoint );

		// longitudinal at the contact point
		chassis.ApplyImpulseAtPoint( w.forwardWS * ( w.longitudinalForce * dt ), w.contactPoint );

		// lateral at a point raised toward the COM height (roll influence)
		v3df relative = w.contactPoint - com;
		relative = relative - up * ( up.dot( relative ) * ( 1.0f - ws.rollInfluence ) );
		chassis.ApplyImpulse( w.sideWS * ( w.lateralForce * dt ), relative );

		// equal and opposite on a dynamic ground body
		if ( w.ground && w.ground->IsDynamic() )
		{
			v3df reaction = ( w.contactNormal * w.suspensionForce + w.forwardWS * w.longitudinalForce + w.sideWS * w.lateralForce ) * ( -dt );
			w.ground->ApplyImpulseAtPoint( reaction, w.contactPoint );
		}
	}

	// 5. aero drag and downforce, assists (as torques)
	float speed = velocity.magnitude();
	if ( speed > 0.0f )
	{
		chassis.ApplyCentralImpulse( velocity * ( -_settings.dragCoefficient * speed * dt ) );
		chassis.ApplyCentralImpulse( up * ( -_settings.downforceCoefficient * speed * speed * dt ) );
	}
	if ( _settings.yawDampingAssist > 0.0f )
	{
		float yawRate = chassis.GetAngularVelocity().dot( up );
		chassis.ApplyTorqueImpulse( up * ( -_settings.yawDampingAssist * yawRate * dt ) );
	}
}

}
