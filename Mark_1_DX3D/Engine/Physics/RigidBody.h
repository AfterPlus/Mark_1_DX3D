#pragma once
#ifndef RIGIDBODY_H
#define RIGIDBODY_H

#include "ParticleModel.h"
#include "PhysicsMaterial.h"
#include "Math/Matrix3.h"
#include "Math/Basis.h"

namespace Physics
{

// How a body moves (Godot's PhysicsServer3D::BodyMode).
enum class BodyMode
{
	Static,         // never moves, infinite mass
	Kinematic,      // moved by the game (SetKinematicTarget); pushes others, is not pushed
	Rigid,          // fully simulated
	RigidLinear     // simulated, but never rotates
};

// How the body's damping meets the world default (Godot's DAMP_MODE_COMBINE / DAMP_MODE_REPLACE).
enum class DampMode
{
	Combine,        // world default + body value
	Replace         // body value only
};

// A rigid body in the style of Godot's GodotBody3D (GODOT_PHYSICS_AND_FOLIAGE_REFERENCE A3, A4, A9, A11):
//   - forces are integrated into velocity BEFORE contacts are solved (IntegrateForces), positions last (IntegrateVelocities);
//   - damping is first order: v *= max(0, 1 - dt * damp), damp in 1/s;
//   - contact penetration is fixed through a separate bias velocity (split impulse) that moves the body without adding real velocity;
//   - rotation is an exact axis-angle step about the centre of mass;
//   - a body is ready to sleep after 0.5 s below 0.1 m/s and 8 deg/s.
//
// Use it alone (Update(dt) = one full step, with the body's own gravity) or inside a PhysicsWorld, which runs the steps in
// Godot's order with collisions in between.
class RigidBody : public ParticleModel
{
public:
	RigidBody( std::shared_ptr<Transform> transform );

	// Rebuilds the transform matrix and the world-space inverse inertia tensor from position + orientation.
	void CalculateDerivedData();

	// One full step on its own: IntegrateForces (with the body's own gravity), IntegrateVelocities, sleep test.
	void Update( const float dt ) override;

	// A4: gravity, damping and forces -> velocity. Clears the applied forces and the bias velocity.
	void IntegrateForces( float dt, const v3df& gravity, float defaultLinearDamp = 0.0f, float defaultAngularDamp = 0.0f );
	// A9: velocity (+ bias velocity) -> new position and orientation, rotating about the centre of mass.
	void IntegrateVelocities( float dt );
	// A11: accumulates still time; true once the body has been slow for long enough to sleep.
	bool SleepTest( float dt );

	// mode
	void SetMode( BodyMode mode );
	BodyMode GetMode() const noexcept { return _mode; }
	bool IsDynamic() const noexcept { return _mode == BodyMode::Rigid || _mode == BodyMode::RigidLinear; }
	// Kinematic bodies: where the body must be at the end of the next step (its velocity is derived from the move).
	void SetKinematicTarget( const v3df& position, const Quaternion& orientation );

	// inertia tensor (body space). SetInertiaTensor takes the tensor, SetInverseInertiaTensor its inverse.
	void SetInertiaTensor( const Matrix3& inertiaTensor ) noexcept;
	void GetInertiaTensor( Matrix3* inertiaTensor ) const;
	Matrix3 GetInertiaTensor() const;
	void SetInverseInertiaTensor( const Matrix3& inverseInertiaTensor );
	void GetInverseInertiaTensor( Matrix3* inverseInertiaTensor ) const;
	Matrix3 GetInverseInertiaTensor() const noexcept { return _inverseInertiaTensor; }
	void GetInverseInertiaTensorWorld( Matrix3* inverseInertiaTensor ) const;
	Matrix3 GetInverseInertiaTensorWorld() const noexcept { return _inverseInertiaTensorWorld; }
	const Basis& GetInverseInertiaWorldBasis() const noexcept { return _invInertiaWorld; }

	// centre of mass, in body space (default: the origin). Set it low for cars (A3 "car tip").
	void SetCenterOfMassLocal( const v3df& com ) { _centerOfMassLocal = com; CalculateDerivedData(); }
	v3df GetCenterOfMassLocal() const noexcept { return _centerOfMassLocal; }
	v3df GetCenterOfMass() const noexcept { return _position + _basis.Xform( _centerOfMassLocal ); }    // world

	// damping, in 1/s (v *= max(0, 1 - dt * damp)). Combined with the world default unless the mode is Replace.
	void SetDamping( const float linearDamping, const float angularDamping );
	void SetLinearDamping( const float linearDamping );
	void SetAngularDamping( const float angularDamping );
	float GetLinearDamping() const noexcept { return _linearDamp; }
	float GetAngularDamping() const noexcept { return _angularDamp; }
	void SetDampMode( DampMode linearMode, DampMode angularMode ) noexcept { _linearDampMode = linearMode; _angularDampMode = angularMode; }

	// material (friction / bounce for contacts)
	void SetMaterial( const PhysicsMaterial& material ) noexcept { _material = material; }
	const PhysicsMaterial& GetMaterial() const noexcept { return _material; }

	// orientation
	void SetOrientation( const Quaternion& orientation );
	void SetOrientation( const float r, const float i, const float j, const float k );
	Quaternion GetOrientation() const noexcept { return _orientation; }
	void GetOrientation( Quaternion* orientation ) const;
	void GetOrientation( Matrix3* matrix ) const;
	void GetOrientation( float matrix[9] ) const;
	const Basis& GetBasis() const noexcept { return _basis; }
	Xform GetXform() const { Xform x; x.basis = _basis; x.origin = _position; return x; }

	// transform
	void GetTransformMat( Matrix4* transform ) const;
	void GetTransformMat( float matrix[16] ) const;
	Matrix4 GetTransformMat() const noexcept { return _transformMatrix; }
	v3df GetPointInWorldSpace( const v3df& point ) const;
	v3df GetDirectionInWorldSpace( const v3df& point ) const;
	v3df GetDirectionInLocalSpace( const v3df& point ) const;
	v3df GetLastFrameAcceleration() const noexcept { return _previousAcceleration; }

	// gravity used by Update(dt) when the body is simulated on its own (m/s^2, world space). Off by default.
	// Inside a PhysicsWorld the world's gravity times the gravity scale is used instead.
	void SetGravity( const v3df& gravity ) noexcept { _gravity = gravity; }
	void SetGravity( const float x, const float y, const float z ) noexcept { _gravity = { x, y, z }; }
	v3df GetGravity() const noexcept { return _gravity; }
	void SetGravityScale( float scale ) noexcept { _gravityScale = scale; }
	float GetGravityScale() const noexcept { return _gravityScale; }

	// angular velocity (rad/s, world space). Historical name: "rotation".
	void AddRotation( const v3df& rotation );
	v3df GetRotation() const noexcept { return _rotation; }
	void SetRotation( const v3df& rotation );
	void SetRotation( const float x, const float y, const float z );
	v3df GetAngularVelocity() const noexcept { return _rotation; }
	void SetAngularVelocity( const v3df& w ) noexcept { _rotation = w; }

	// velocities of the step before (restitution uses them) and the split-impulse bias velocities
	v3df GetPreviousLinearVelocity() const noexcept { return _prevLinearVelocity; }
	v3df GetPreviousAngularVelocity() const noexcept { return _prevAngularVelocity; }
	v3df GetBiasedLinearVelocity() const noexcept { return _biasedLinearVelocity; }
	v3df GetBiasedAngularVelocity() const noexcept { return _biasedAngularVelocity; }

	// velocity of a world point fixed to the body
	v3df GetVelocityAtPoint( const v3df& worldPoint ) const { return _velocity + _rotation % ( worldPoint - GetCenterOfMass() ); }

	// axis locks (zero those velocity components every step)
	void SetAxisLock( bool linearX, bool linearY, bool linearZ, bool angularX, bool angularY, bool angularZ );

	// sleeping (A11)
	void SetActive( const bool active = true );
	void SetCanRest( const bool canRest );
	void SetCanSleep( const bool canSleep ) { SetCanRest( canSleep ); }
	bool GetCanSleep() const noexcept { return _canRest; }
	bool GetActive() const noexcept { return _isActive; }
	float GetStillTime() const noexcept { return _stillTime; }
	void SetSleepThresholds( float linear, float angular, float timeBeforeSleep ) noexcept { _sleepLinear = linear; _sleepAngular = angular; _timeBeforeSleep = timeBeforeSleep; }

	// continuous collision detection (A10)
	void SetContinuousCollisionDetection( bool enabled ) noexcept { _continuousCd = enabled; }
	bool GetContinuousCollisionDetection() const noexcept { return _continuousCd; }

	// forces (consumed by the next step) and constant forces (kept)
	void AddVelocity( const v3df& velocity );
	void AddTorque( const v3df& torque );
	void AddForce( const v3df& force );
	void AddForceAtPoint( const v3df& force, const v3df& point );      // point in world space
	void AddForceAtBodyPoint( const v3df& force, const v3df& point );  // point in body space
	void SetConstantForce( const v3df& force ) noexcept { _constantForce = force; }
	void SetConstantTorque( const v3df& torque ) noexcept { _constantTorque = torque; }

	// impulses. r = application point minus the centre of mass (world space).
	void ApplyCentralImpulse( const v3df& impulse );
	void ApplyImpulse( const v3df& impulse, const v3df& r );
	void ApplyImpulseAtPoint( const v3df& impulse, const v3df& worldPoint ) { ApplyImpulse( impulse, worldPoint - GetCenterOfMass() ); }
	void ApplyTorqueImpulse( const v3df& torqueImpulse );
	// Split-impulse position correction: changes only the bias velocity. maxAngular > 0 caps the angular change.
	void ApplyBiasImpulse( const v3df& impulse, const v3df& r, float maxAngular = 0.0f );

	void ResetForces() override;
private:
	void UpdateWorldInertia();

	BodyMode _mode = BodyMode::Rigid;
	bool _isActive = true;
	bool _canRest = true;
	float _stillTime = 0.0f;
	float _sleepLinear = 0.1f;                      // m/s
	float _sleepAngular = 8.0f * 3.14159265f / 180.0f; // rad/s
	float _timeBeforeSleep = 0.5f;                  // s
	bool _continuousCd = false;
	bool _lock[6] = { false, false, false, false, false, false };

	v3df _previousAcceleration;
	v3df _gravity = { 0.0f, 0.0f, 0.0f };
	float _gravityScale = 1.0f;

	v3df _torque;
	v3df _rotation;                 // angular velocity
	v3df _constantForce;
	v3df _constantTorque;
	v3df _prevLinearVelocity;
	v3df _prevAngularVelocity;
	v3df _biasedLinearVelocity;
	v3df _biasedAngularVelocity;

	float _linearDamp = 0.0f;
	float _angularDamp = 0.0f;
	DampMode _linearDampMode = DampMode::Combine;
	DampMode _angularDampMode = DampMode::Combine;

	PhysicsMaterial _material;

	bool _hasKinematicTarget = false;
	v3df _kinematicPosition;
	Quaternion _kinematicOrientation;

	v3df _centerOfMassLocal;
	Quaternion _orientation;
	Basis _basis;                   // rotation part of the transform
	Matrix4 _transformMatrix;
	Matrix3 _inverseInertiaTensor;  // body space
	Matrix3 _inverseInertiaTensorWorld;
	Basis _invInertiaLocal;
	Basis _invInertiaWorld;         // R * I^-1 * R^T
};

}

#endif
