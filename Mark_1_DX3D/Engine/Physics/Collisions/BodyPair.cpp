#include "BodyPair.h"

namespace Physics
{

static inline float InvMass( const RigidBody& b ) { return b.IsDynamic() ? b.GetInverseMass() : 0.0f; }

static inline void Impulse( RigidBody& b, const v3df& j, const v3df& r )
{
	if ( b.IsDynamic() ) b.ApplyImpulse( j, r );
}

static inline void BiasImpulse( RigidBody& b, const v3df& j, const v3df& r, float maxAngular )
{
	if ( b.IsDynamic() ) b.ApplyBiasImpulse( j, r, maxAngular );
}

static inline v3df PointVelocity( const RigidBody& b, const v3df& r ) { return b.GetVelocity() + b.GetAngularVelocity() % r; }
static inline v3df PointBiasVelocity( const RigidBody& b, const v3df& r ) { return b.GetBiasedLinearVelocity() + b.GetBiasedAngularVelocity() % r; }
static inline v3df PointPrevVelocity( const RigidBody& b, const v3df& r ) { return b.GetPreviousLinearVelocity() + b.GetPreviousAngularVelocity() % r; }

// dot(n, (I^-1 (r x n)) x r): the angular part of the effective mass along n.
static inline float AngularTerm( const RigidBody& b, const v3df& r, const v3df& n )
{
	if ( !b.IsDynamic() ) return 0.0f;
	v3df t = b.GetInverseInertiaWorldBasis().Xform( r % n ) % r;
	return n.dot( t );
}

BodyPair::BodyPair( WorldBody* a, int shapeA, WorldBody* b, int shapeB ) :
	_a( a ), _b( b ), _shapeA( shapeA ), _shapeB( shapeB ), _contactCount( 0 ), _collided( false )
{
}

v3df BodyPair::GetContactWorldA( int i ) const
{
	return _a->body->GetBasis().Xform( _contacts[i].localA ) + _a->body->GetPosition();
}

v3df BodyPair::GetContactWorldB( int i ) const
{
	return _b->body->GetBasis().Xform( _contacts[i].localB ) + _b->body->GetPosition();
}

// A6 "validate_contacts": a contact is dropped if the narrow phase did not refresh it last step, or if the bodies have
// moved apart (along or across the normal) by more than contact_max_separation.
void BodyPair::ValidateContacts( const SolverSettings& settings )
{
	for ( int i = 0; i < _contactCount; )
	{
		ContactPoint& c = _contacts[i];
		bool keep = c.used;
		if ( keep )
		{
			v3df gA = GetContactWorldA( i );
			v3df gB = GetContactWorldB( i );
			v3df diff = gA - gB;
			float depth = c.normal.dot( diff );
			v3df slide = diff - c.normal * depth;
			if ( depth < -settings.contactMaxSeparation || slide.magnitude() > settings.contactMaxSeparation )
				keep = false;
		}

		if ( !keep )
		{
			_contacts[i] = _contacts[_contactCount - 1];
			_contactCount--;
			continue;
		}
		c.used = false;
		i++;
	}
}

// A6 "contact_added_callback": recycle a nearby old point (keeps its accumulated impulses = warm start); otherwise add
// it, and with the manifold full keep the deepest four.
void BodyPair::ContactAdded( const v3df& pointA, const v3df& pointB, const v3df& normal, const SolverSettings& settings )
{
	const RigidBody& A = *_a->body;
	const RigidBody& B = *_b->body;
	v3df localA = A.GetBasis().XformInv( pointA - A.GetPosition() );
	v3df localB = B.GetBasis().XformInv( pointB - B.GetPosition() );
	float depth = normal.dot( pointA - pointB );
	float recycle2 = settings.contactRecycleRadius * settings.contactRecycleRadius;

	for ( int i = 0; i < _contactCount; i++ )
	{
		ContactPoint& c = _contacts[i];
		if ( ( c.localA - localA ).squareMagnitude() < recycle2 && ( c.localB - localB ).squareMagnitude() < recycle2 )
		{
			c.localA = localA;
			c.localB = localB;
			c.normal = normal;
			c.depth = depth;
			c.used = true;
			return;
		}
	}

	ContactPoint fresh;
	fresh.localA = localA;
	fresh.localB = localB;
	fresh.normal = normal;
	fresh.depth = depth;
	fresh.used = true;

	if ( _contactCount < MaxContacts )
	{
		_contacts[_contactCount++] = fresh;
		return;
	}

	// Full: drop the shallowest of the five (the new one included).
	int shallowest = -1;
	float least = depth;
	for ( int i = 0; i < _contactCount; i++ )
	{
		float d = _contacts[i].normal.dot( GetContactWorldA( i ) - GetContactWorldB( i ) );
		if ( d < least ) { least = d; shallowest = i; }
	}
	if ( shallowest >= 0 )
		_contacts[shallowest] = fresh;
}

bool BodyPair::Setup( float dt, const SolverSettings& settings )
{
	ValidateContacts( settings );

	// Narrow phase relative to A's origin (precision far from the world origin).
	v3df offset = _a->body->GetPosition();
	Xform xa = _a->ShapeXform( _shapeA );
	Xform xb = _b->ShapeXform( _shapeB );
	xa.origin -= offset;
	xb.origin -= offset;

	bool touched = false;
	CollideShapes( *_a->shapes[_shapeA].shape, xa, *_b->shapes[_shapeB].shape, xb,
		[&]( const v3df& pointA, const v3df& pointB, const v3df& normal )
		{
			touched = true;
			ContactAdded( pointA + offset, pointB + offset, normal, settings );
		} );

	if ( !touched )
	{
		// A10: only when not already colliding.
		if ( _a->body->GetContinuousCollisionDetection() ) TestCcd( _a, _shapeA, _b, _shapeB, dt );
		if ( _b->body->GetContinuousCollisionDetection() ) TestCcd( _b, _shapeB, _a, _shapeA, dt );
	}

	_collided = touched;
	return touched;
}

// A10: Godot's "speculative slow-down" CCD. A body moving more than 30% of its size along its velocity this step has
// its support points ray-cast forward against the other shape; on a hit the velocity is cut so it arrives at the hit
// (plus 1% of its size) and the normal contact solver takes over next step.
bool BodyPair::TestCcd( WorldBody* mover, int moverShape, WorldBody* other, int otherShape, float dt )
{
	RigidBody& body = *mover->body;
	if ( !body.IsDynamic() || !body.GetActive() ) return false;

	v3df motion = body.GetVelocity() * dt;
	float length = motion.magnitude();
	if ( length < 1e-6f ) return false;
	v3df direction = motion * ( 1.0f / length );

	const Shape& shape = *mover->shapes[moverShape].shape;
	Xform xf = mover->ShapeXform( moverShape );
	v3df localDirection = xf.basis.XformInv( direction );

	v3df supports[16];
	int count = shape.GetSupports( localDirection, supports, 16 );
	v3df back[16];
	int backCount = shape.GetSupports( localDirection * -1.0f, back, 16 );
	if ( count == 0 || backCount == 0 ) return false;

	float extent = supports[0].dot( localDirection ) - back[0].dot( localDirection );
	if ( length < extent * 0.3f ) return false;

	const Shape& target = *other->shapes[otherShape].shape;
	Xform targetXf = other->ShapeXform( otherShape );

	float best = FLT_MAX;
	for ( int i = 0; i < count; i++ )
	{
		v3df support = xf.Xf( supports[i] );
		v3df from = support - motion * 0.1f;     // start 10% behind
		v3df localFrom = targetXf.XfInv( from );
		v3df localDir = targetXf.basis.XformInv( direction );
		float distance;
		v3df normal;
		if ( target.IntersectRay( localFrom, localDir, length * 1.1f, distance, normal ) )
			best = ( std::min )( best, distance - length * 0.1f );
	}

	if ( best == FLT_MAX ) return false;

	float newLength = ( std::max )( 0.0f, best + extent * 0.01f );
	if ( newLength < length )
		body.SetVelocity( direction * ( newLength / dt ) );
	return true;
}

bool BodyPair::PreSolve( float dt, const SolverSettings& settings )
{
	RigidBody& A = *_a->body;
	RigidBody& B = *_b->body;

	if ( !_collided || ( !A.IsDynamic() && !B.IsDynamic() ) )
	{
		for ( int i = 0; i < _contactCount; i++ ) _contacts[i].active = false;
		return false;
	}

	float invMassA = InvMass( A ), invMassB = InvMass( B );
	v3df comA = A.GetCenterOfMass(), comB = B.GetCenterOfMass();
	float bounceCombined = PhysicsMaterial::CombineBounce( A.GetMaterial(), B.GetMaterial() );
	bool anyActive = false;

	for ( int i = 0; i < _contactCount; i++ )
	{
		ContactPoint& c = _contacts[i];
		c.active = false;

		v3df globalA = GetContactWorldA( i );
		v3df globalB = GetContactWorldB( i );
		c.depth = c.normal.dot( globalA - globalB );
		if ( c.depth <= 0.0f ) continue;     // not touching

		c.active = true;
		anyActive = true;

		c.rA = globalA - comA;
		c.rB = globalB - comB;

		// Effective mass along the normal.
		float k = invMassA + invMassB + AngularTerm( A, c.rA, c.normal ) + AngularTerm( B, c.rB, c.normal );
		c.massNormal = k > 0.0f ? 1.0f / k : 0.0f;

		// Penetration correction target, only beyond the slop.
		c.bias = settings.contactBias / dt * ( std::max )( 0.0f, c.depth - settings.contactMaxPenetration );
		c.accBiasImpulse = 0.0f;
		c.accBiasImpulseCenterOfMass = 0.0f;

		// Warm start: re-apply last step's accumulated impulse.
		v3df j = c.normal * c.accNormalImpulse + c.accTangentImpulse;
		Impulse( A, j * -1.0f, c.rA );
		Impulse( B, j, c.rB );

		// Restitution from the velocities before this step's forces.
		v3df prevDv = PointPrevVelocity( B, c.rB ) - PointPrevVelocity( A, c.rA );
		c.bounce = bounceCombined * c.normal.dot( prevDv );
	}

	return anyActive;
}

void BodyPair::Solve( float dt, const SolverSettings& settings )
{
	RigidBody& A = *_a->body;
	RigidBody& B = *_b->body;
	float invMassA = InvMass( A ), invMassB = InvMass( B );
	float friction = PhysicsMaterial::CombineFriction( A.GetMaterial(), B.GetMaterial() );
	float maxBiasRotation = settings.maxBiasRotation / dt;
	(void)dt;

	for ( int i = 0; i < _contactCount; i++ )
	{
		ContactPoint& c = _contacts[i];
		if ( !c.active ) continue;
		const v3df& n = c.normal;

		// (a) Penetration correction on the bias velocity (split impulse).
		{
			v3df dbv = PointBiasVelocity( B, c.rB ) - PointBiasVelocity( A, c.rA );
			float vbn = dbv.dot( n );
			if ( fabsf( -vbn + c.bias ) > settings.minVelocity )
			{
				float jbn = ( -vbn + c.bias ) * c.massNormal;
				float old = c.accBiasImpulse;
				c.accBiasImpulse = ( std::max )( old + jbn, 0.0f );
				v3df jb = n * ( c.accBiasImpulse - old );
				BiasImpulse( A, jb * -1.0f, c.rA, maxBiasRotation );
				BiasImpulse( B, jb, c.rB, maxBiasRotation );

				// Second pass through the centre of mass only: fix penetration by moving, not by spinning.
				dbv = PointBiasVelocity( B, c.rB ) - PointBiasVelocity( A, c.rA );
				vbn = dbv.dot( n );
				float invMassSum = invMassA + invMassB;
				if ( invMassSum > 0.0f && fabsf( -vbn + c.bias ) > settings.minVelocity )
				{
					float jbnCom = ( -vbn + c.bias ) / invMassSum;
					float oldCom = c.accBiasImpulseCenterOfMass;
					c.accBiasImpulseCenterOfMass = ( std::max )( oldCom + jbnCom, 0.0f );
					v3df jc = n * ( c.accBiasImpulseCenterOfMass - oldCom );
					BiasImpulse( A, jc * -1.0f, v3df( 0.0f, 0.0f, 0.0f ), 0.0f );
					BiasImpulse( B, jc, v3df( 0.0f, 0.0f, 0.0f ), 0.0f );
				}
			}
		}

		// (b) Normal impulse: non-penetration and restitution. Clamp the ACCUMULATED impulse, not the delta.
		v3df dv = PointVelocity( B, c.rB ) - PointVelocity( A, c.rA );
		float vn = dv.dot( n );
		if ( fabsf( vn ) > settings.minVelocity || c.bounce != 0.0f )
		{
			float jn = -( c.bounce + vn ) * c.massNormal;
			float old = c.accNormalImpulse;
			c.accNormalImpulse = ( std::max )( old + jn, 0.0f );
			v3df j = n * ( c.accNormalImpulse - old );
			Impulse( A, j * -1.0f, c.rA );
			Impulse( B, j, c.rB );
		}

		// (c) Friction: isotropic Coulomb cone, limited by mu * accumulated normal impulse.
		v3df dtv = PointVelocity( B, c.rB ) - PointVelocity( A, c.rA );
		v3df tv = dtv - n * n.dot( dtv );
		float tvLength = tv.magnitude();
		if ( tvLength > settings.minVelocity )
		{
			v3df t = tv * ( 1.0f / tvLength );
			float kt = invMassA + invMassB + AngularTerm( A, c.rA, t ) + AngularTerm( B, c.rB, t );
			if ( kt > 0.0f )
			{
				v3df jt = t * ( -tvLength / kt );
				v3df old = c.accTangentImpulse;
				c.accTangentImpulse += jt;
				float maxFriction = friction * c.accNormalImpulse;
				float size = c.accTangentImpulse.magnitude();
				if ( size > maxFriction )
					c.accTangentImpulse *= ( size > 0.0f ? maxFriction / size : 0.0f );
				v3df j = c.accTangentImpulse - old;
				Impulse( A, j * -1.0f, c.rA );
				Impulse( B, j, c.rB );
			}
		}
	}
}

}
