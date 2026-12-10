#include "PhysicsCommon.h"
#include "RigidBody.h"

namespace Physics
{

static Basis ToBasis( const Matrix3& m )
{
	return Basis( m._data[0], m._data[1], m._data[2], m._data[3], m._data[4], m._data[5], m._data[6], m._data[7], m._data[8] );
}

static Matrix3 ToMatrix3( const Basis& b )
{
	return Matrix3( b.m[0][0], b.m[0][1], b.m[0][2], b.m[1][0], b.m[1][1], b.m[1][2], b.m[2][0], b.m[2][1], b.m[2][2] );
}

RigidBody::RigidBody( std::shared_ptr<Transform> transform ) : ParticleModel( transform )
{
	_mass = 5.0f;
	_inverseMass = 1.0f / 5.0f;
	_drag = 1.0f;

	_canRest = true;
	SetActive( true );

	// A 1 m cube of 5 kg until the owner sets something else.
	Matrix3 tensor;
	tensor.SetBlockInertiaTensor( v3df( 0.5f, 0.5f, 0.5f ), _mass );
	SetInertiaTensor( tensor );
	ResetForces();
	CalculateDerivedData();
}

void RigidBody::CalculateDerivedData()
{
	_orientation.normalise();
	CalculateTransformMatrix( _transformMatrix, _position, _orientation );
	_basis = Basis::FromQuaternion( _orientation );
	UpdateWorldInertia();
	if ( _transform )
		_transform->SetPosition( _position );
}

// A3: _inv_inertia_tensor = R * I^-1 * R^T, refreshed whenever the orientation changes.
void RigidBody::UpdateWorldInertia()
{
	if ( !IsDynamic() || _mode == BodyMode::RigidLinear )
	{
		_invInertiaWorld = Basis::Diagonal( v3df( 0.0f, 0.0f, 0.0f ) );
	}
	else
	{
		_invInertiaWorld = _basis * _invInertiaLocal * _basis.Transposed();
	}
	_inverseInertiaTensorWorld = ToMatrix3( _invInertiaWorld );
}

void RigidBody::Update( const float dt )
{
	if ( !_isActive ) return;

	IntegrateForces( dt, _gravity );
	IntegrateVelocities( dt );
	ResetForces();

	if ( SleepTest( dt ) )
		SetActive( false );
}

// A4. Godot's GodotBody3D::integrate_forces.
void RigidBody::IntegrateForces( float dt, const v3df& gravity, float defaultLinearDamp, float defaultAngularDamp )
{
	_prevLinearVelocity = _velocity;
	_prevAngularVelocity = _rotation;

	if ( _mode == BodyMode::Kinematic )
	{
		// The velocity comes from the move the game asked for.
		if ( _hasKinematicTarget && dt > 0.0f )
		{
			_velocity = ( _kinematicPosition - _position ) * ( 1.0f / dt );

			// delta rotation = target * current^-1, as axis * angle
			Quaternion inverse( _orientation.r, -_orientation.i, -_orientation.j, -_orientation.k );
			Quaternion delta = QuaternionMultiply( _kinematicOrientation, inverse );
			if ( delta.r < 0.0f ) { delta.r = -delta.r; delta.i = -delta.i; delta.j = -delta.j; delta.k = -delta.k; }
			float s = sqrtf( delta.i * delta.i + delta.j * delta.j + delta.k * delta.k );
			if ( s > 1e-6f )
			{
				float angle = 2.0f * atan2f( s, delta.r );
				_rotation = v3df( delta.i / s, delta.j / s, delta.k / s ) * ( angle / dt );
			}
			else
			{
				_rotation = v3df( 0.0f, 0.0f, 0.0f );
			}
		}
		_previousAcceleration = v3df( 0.0f, 0.0f, 0.0f );
	}
	else if ( IsDynamic() )
	{
		float linearDamp = _linearDampMode == DampMode::Combine ? defaultLinearDamp + _linearDamp : _linearDamp;
		float angularDamp = _angularDampMode == DampMode::Combine ? defaultAngularDamp + _angularDamp : _angularDamp;

		v3df force = gravity * _gravityScale * _mass + _netForce + _constantForce + _acceleration * _mass;
		v3df torque = _torque + _constantTorque;

		// First-order damping, then the forces (semi-implicit Euler).
		_velocity *= ( std::max )( 0.0f, 1.0f - dt * linearDamp );
		_rotation *= ( std::max )( 0.0f, 1.0f - dt * angularDamp );

		_previousAcceleration = force * _inverseMass;
		_velocity.AddScaledVector( force, _inverseMass * dt );
		_rotation.AddScaledVector( _invInertiaWorld.Xform( torque ), dt );
	}

	_netForce = { 0.0f, 0.0f, 0.0f };
	_torque = { 0.0f, 0.0f, 0.0f };
	_biasedLinearVelocity = { 0.0f, 0.0f, 0.0f };
	_biasedAngularVelocity = { 0.0f, 0.0f, 0.0f };
}

// A9. Godot's GodotBody3D::integrate_velocities.
void RigidBody::IntegrateVelocities( float dt )
{
	if ( _mode == BodyMode::Static )
		return;

	// axis locks
	if ( _lock[0] ) { _velocity.x = 0.0f; _biasedLinearVelocity.x = 0.0f; }
	if ( _lock[1] ) { _velocity.y = 0.0f; _biasedLinearVelocity.y = 0.0f; }
	if ( _lock[2] ) { _velocity.z = 0.0f; _biasedLinearVelocity.z = 0.0f; }
	if ( _lock[3] ) { _rotation.x = 0.0f; _biasedAngularVelocity.x = 0.0f; }
	if ( _lock[4] ) { _rotation.y = 0.0f; _biasedAngularVelocity.y = 0.0f; }
	if ( _lock[5] ) { _rotation.z = 0.0f; _biasedAngularVelocity.z = 0.0f; }

	if ( _mode == BodyMode::Kinematic )
	{
		if ( _hasKinematicTarget )
		{
			_position = _kinematicPosition;
			_orientation = _kinematicOrientation;
			_hasKinematicTarget = false;
		}
		CalculateDerivedData();
		return;
	}

	v3df totalAngular = _rotation + _biasedAngularVelocity;
	float angularSpeed = totalAngular.magnitude();
	if ( _mode != BodyMode::RigidLinear && angularSpeed > 0.0f )
	{
		// Exact axis-angle step about the centre of mass (not the origin).
		v3df comBefore = _basis.Xform( _centerOfMassLocal );
		Quaternion step = QuaternionFromAxisAngle( totalAngular * ( 1.0f / angularSpeed ), angularSpeed * dt );
		_orientation = QuaternionMultiply( step, _orientation );
		_orientation.normalise();
		v3df comAfter = Basis::FromQuaternion( _orientation ).Xform( _centerOfMassLocal );
		_position += comBefore - comAfter;
	}

	_position.AddScaledVector( _velocity + _biasedLinearVelocity, dt );
	CalculateDerivedData();
}

// A11: ready to sleep after timeBeforeSleep seconds below both thresholds.
bool RigidBody::SleepTest( float dt )
{
	if ( !IsDynamic() )
		return true;

	if ( _rotation.magnitude() < _sleepAngular && _velocity.magnitude() < _sleepLinear )
		_stillTime += dt;
	else
		_stillTime = 0.0f;

	return _canRest && _stillTime >= _timeBeforeSleep;
}

void RigidBody::SetMode( BodyMode mode )
{
	_mode = mode;
	if ( !IsDynamic() )
	{
		_inverseMass = 0.0f;
	}
	else if ( _mass > 0.0f )
	{
		_inverseMass = 1.0f / _mass;
	}
	UpdateWorldInertia();
}

void RigidBody::SetKinematicTarget( const v3df& position, const Quaternion& orientation )
{
	_kinematicPosition = position;
	_kinematicOrientation = orientation;
	_kinematicOrientation.normalise();
	_hasKinematicTarget = true;
	SetActive( true );
}

void RigidBody::SetAxisLock( bool linearX, bool linearY, bool linearZ, bool angularX, bool angularY, bool angularZ )
{
	_lock[0] = linearX; _lock[1] = linearY; _lock[2] = linearZ;
	_lock[3] = angularX; _lock[4] = angularY; _lock[5] = angularZ;
}

#pragma region Inertia_Tensor
void RigidBody::SetInertiaTensor( const Matrix3& inertiaTensor ) noexcept
{
	_inverseInertiaTensor.SetInverse( inertiaTensor );
	_invInertiaLocal = ToBasis( _inverseInertiaTensor );
	UpdateWorldInertia();
}

void RigidBody::GetInertiaTensor( Matrix3* inertiaTensor ) const
{
	inertiaTensor->SetInverse( _inverseInertiaTensorWorld );
}

Matrix3 RigidBody::GetInertiaTensor() const
{
	Matrix3 it;
	GetInertiaTensor( &it );
	return it;
}

void RigidBody::SetInverseInertiaTensor( const Matrix3& inverseIntertiaTensor )
{
	_inverseInertiaTensor = inverseIntertiaTensor;
	_invInertiaLocal = ToBasis( _inverseInertiaTensor );
	UpdateWorldInertia();
}

void RigidBody::GetInverseInertiaTensor( Matrix3* inverseInertiaTensor ) const
{
	*inverseInertiaTensor = _inverseInertiaTensor;
}

void RigidBody::GetInverseInertiaTensorWorld( Matrix3* inverseInertiaTensor ) const
{
	*inverseInertiaTensor = _inverseInertiaTensorWorld;
}
#pragma endregion

#pragma region Damping
void RigidBody::SetDamping( const float linearDamping, const float angularDamping )
{
	_linearDamp = linearDamping;
	_angularDamp = angularDamping;
}

void RigidBody::SetLinearDamping( const float linearDamping )
{
	_linearDamp = linearDamping;
}

void RigidBody::SetAngularDamping( const float angularDamping )
{
	_angularDamp = angularDamping;
}
#pragma endregion

#pragma region Orientation
void RigidBody::SetOrientation( const Quaternion& orientation )
{
	_orientation = orientation;
	_orientation.normalise();
}

void RigidBody::SetOrientation( const float r, const float i, const float j, const float k )
{
	_orientation.r = r;
	_orientation.i = i;
	_orientation.j = j;
	_orientation.k = k;
	_orientation.normalise();
}

void RigidBody::GetOrientation( Quaternion* orientation ) const
{
	*orientation = _orientation;
}

void RigidBody::GetOrientation( Matrix3* matrix ) const
{
	GetOrientation( matrix->_data );
}

void RigidBody::GetOrientation( float matrix[9] ) const
{
	matrix[0] = _transformMatrix._data[0];
	matrix[1] = _transformMatrix._data[1];
	matrix[2] = _transformMatrix._data[2];

	matrix[3] = _transformMatrix._data[4];
	matrix[4] = _transformMatrix._data[5];
	matrix[5] = _transformMatrix._data[6];

	matrix[6] = _transformMatrix._data[8];
	matrix[7] = _transformMatrix._data[9];
	matrix[8] = _transformMatrix._data[10];
}
#pragma endregion

#pragma region Transform
void RigidBody::GetTransformMat( Matrix4* transform ) const
{
	memcpy( transform, &_transformMatrix._data, sizeof( float ) * 12 );
}

void RigidBody::GetTransformMat( float matrix[16] ) const
{
	memcpy( matrix, _transformMatrix._data, sizeof( float ) * 12 );
	matrix[12] = matrix[13] = matrix[14] = 0;
	matrix[15] = 1;
}

v3df RigidBody::GetPointInWorldSpace( const v3df& point ) const
{
	return _transformMatrix.Transform( point );
}

v3df RigidBody::GetDirectionInWorldSpace( const v3df& point ) const
{
	return _transformMatrix.TransformDirection( point );
}

v3df RigidBody::GetDirectionInLocalSpace( const v3df& point ) const
{
	return _transformMatrix.TransformInverDirection( point );
}
#pragma endregion

#pragma region Rotation
// The rotation is the angular velocity (rad/s); the orientation is set separately with SetOrientation.
void RigidBody::SetRotation( const v3df& rotation )
{
	_rotation = rotation;
}

void RigidBody::SetRotation( const float x, const float y, const float z )
{
	_rotation.x = x;
	_rotation.y = y;
	_rotation.z = z;
}

void RigidBody::AddRotation( const v3df& deltaRotation )
{
	_rotation += deltaRotation;
}
#pragma endregion

#pragma region Sleeping
void RigidBody::SetActive( const bool active )
{
	if ( active )
	{
		_isActive = true;
		_stillTime = 0.0f;
	}
	else
	{
		_isActive = false;
		_velocity = { 0.0f, 0.0f, 0.0f };
		_rotation = { 0.0f, 0.0f, 0.0f };
		_biasedLinearVelocity = { 0.0f, 0.0f, 0.0f };
		_biasedAngularVelocity = { 0.0f, 0.0f, 0.0f };
	}
}

void RigidBody::SetCanRest( const bool canSleep )
{
	_canRest = canSleep;
	if ( !canSleep && !_isActive )
		SetActive();
}
#pragma endregion

#pragma region Forces
void RigidBody::AddVelocity( const v3df& deltaVelocity )
{
	_velocity += deltaVelocity;
}

void RigidBody::AddTorque( const v3df& torque )
{
	_torque += torque;
	_isActive = true;
}

void RigidBody::AddForce( const v3df& force )
{
	ParticleModel::AddForce( force );
	_isActive = true;
}

// point is in world space: the force goes to the centre of mass, and (point - centre of mass) x force to the torque.
void RigidBody::AddForceAtPoint( const v3df& force, const v3df& point )
{
	v3df pt = point - GetCenterOfMass();
	_netForce += force;
	_torque += pt % force;
	_isActive = true;
}

void RigidBody::AddForceAtBodyPoint( const v3df& force, const v3df& point )
{
	AddForceAtPoint( force, GetPointInWorldSpace( point ) );
}

void RigidBody::ApplyCentralImpulse( const v3df& impulse )
{
	_velocity.AddScaledVector( impulse, _inverseMass );
}

// A4: v += J * inv_mass;  w += I^-1 * (r x J)
void RigidBody::ApplyImpulse( const v3df& impulse, const v3df& r )
{
	_velocity.AddScaledVector( impulse, _inverseMass );
	_rotation += _invInertiaWorld.Xform( r % impulse );
}

void RigidBody::ApplyTorqueImpulse( const v3df& torqueImpulse )
{
	_rotation += _invInertiaWorld.Xform( torqueImpulse );
}

void RigidBody::ApplyBiasImpulse( const v3df& impulse, const v3df& r, float maxAngular )
{
	_biasedLinearVelocity.AddScaledVector( impulse, _inverseMass );

	v3df deltaAngular = _invInertiaWorld.Xform( r % impulse );
	if ( maxAngular > 0.0f )
	{
		float size = deltaAngular.magnitude();
		if ( size > maxAngular )
			deltaAngular *= maxAngular / size;
	}
	_biasedAngularVelocity += deltaAngular;
}

void RigidBody::ResetForces()
{
	ParticleModel::ResetForces();
	_torque = { 0.0f, 0.0f, 0.0f };
}
#pragma endregion
}
