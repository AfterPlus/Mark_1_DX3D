#pragma once
#ifndef PHYSICS_RAYCASTVEHICLE_H
#define PHYSICS_RAYCASTVEHICLE_H

#include "../PhysicsWorld.h"

namespace Physics
{
	// Piecewise-linear curve (Jolt's LinearCurve): engine torque curves etc.
	struct LinearCurve
	{
		std::vector<std::pair<float, float>> points;     // sorted by x

		void Clear() { points.clear(); }
		void AddPoint( float x, float y ) { points.push_back( { x, y } ); }
		float Evaluate( float x ) const;
	};

	// Pacejka "Magic Formula" (A15.3): F(slip) = D sin(C atan(B slip - E (B slip - atan(B slip)))).
	// Rises to a peak and then falls off; the fall-off past the peak is what lets a car drift.
	struct PacejkaCurve
	{
		float B, C, D, E;
		float Evaluate( float slip ) const;
		// Slip where the curve peaks (found numerically), handy for tuning and read-outs.
		float PeakSlip( float maxSlip ) const;
	};

	struct VehicleWheelSettings
	{
		v3df connectionPoint;                   // suspension hard point, chassis space
		float radius = 0.33f;
		float suspensionRestLength = 0.15f;     // A13 defaults
		float suspensionTravel = 0.2f;          // +/- around the rest length
		float suspensionStiffness = 5.88f;      // per kg of chassis mass
		float dampingCompression = 0.83f;       // per kg
		float dampingRelaxation = 0.88f;        // per kg
		float maxSuspensionForce = 6000.0f;     // N
		float rollInfluence = 0.1f;             // 0 = side force at COM height (no roll), 1 = at the contact point
		bool steering = false;
		float maxSteerAngle = 0.0f;             // radians
		float inertia = 1.2f;                   // kg m^2 (lower = spins up / locks more easily)
		float angularDamping = 0.2f;            // 1/s
		float maxBrakeTorque = 1500.0f;         // N m
		float maxHandBrakeTorque = 4000.0f;     // N m (0 on the front wheels so only the rear locks)
		float rollingResistance = 0.015f;       // torque = this * load * radius
		float grip = 1.0f;                      // tyre friction coefficient
		PacejkaCurve longitudinal = { 14.0f, 1.65f, 1.0f, 0.0f };      // over slip ratio (peak ~10%)
		PacejkaCurve lateral = { 12.0f, 1.3f, 1.0f, -0.5f };           // over slip angle in radians (peak ~10 deg)
	};

	// Live state of one wheel.
	struct VehicleWheelState
	{
		bool inContact = false;
		v3df hardPointWS, directionWS, axleWS;  // ray start, suspension direction (down), wheel axle (right)
		v3df contactPoint, contactNormal;
		v3df forwardWS, sideWS;                 // tyre frame on the ground plane
		RigidBody* ground = nullptr;
		float surfaceFriction = 1.0f;           // from the ground's SurfaceType
		float suspensionLength = 0.0f;
		float suspensionRelativeVelocity = 0.0f;
		float clippedInvContactDot = 1.0f;
		float suspensionForce = 0.0f;           // N: the tyre load
		float steerAngle = 0.0f;
		float omega = 0.0f;                     // rad/s
		float rotation = 0.0f;                  // radians, for drawing
		float slipRatio = 0.0f;                 // 0 = rolling, +: spinning, -: locking
		float slipAngle = 0.0f;                 // radians
		float skidInfo = 1.0f;                  // 1 = grip, < 1 = over the friction ellipse (tyre smoke / skid sound)
		float longitudinalForce = 0.0f;         // N, along forwardWS
		float lateralForce = 0.0f;              // N, along sideWS
		float driveTorque = 0.0f;
		float brakeTorque = 0.0f;
		bool locked = false;
	};

	struct VehicleEngineSettings
	{
		float maxTorque = 500.0f;               // N m
		float minRpm = 1000.0f;
		float maxRpm = 6000.0f;
		float inertia = 0.5f;                   // kg m^2
		float angularDamping = 0.2f;            // 1/s
		LinearCurve normalizedTorque;           // torque share over rpm / maxRpm (default: 0 -> 0.8, 0.66 -> 1, 1 -> 0.8)
	};

	enum class TransmissionMode { Auto, Manual };

	struct VehicleTransmissionSettings
	{
		TransmissionMode mode = TransmissionMode::Auto;
		std::vector<float> gearRatios = { 2.66f, 1.78f, 1.3f, 1.0f, 0.74f };
		std::vector<float> reverseGearRatios = { -2.90f };
		float switchTime = 0.5f;                // s with the clutch open while changing gear
		float clutchReleaseTime = 0.3f;         // s to close the clutch again
		float shiftUpRpm = 4000.0f;
		float shiftDownRpm = 2000.0f;
		float clutchStrength = 10.0f;           // N m per rad/s of clutch slip
	};

	// One axle's differential (A14.5): which wheels, ratio, split, and limited-slip behaviour.
	struct VehicleDifferentialSettings
	{
		int leftWheel = -1;
		int rightWheel = -1;
		float differentialRatio = 3.42f;
		float leftRightSplit = 0.5f;            // 0 = all to the left, 1 = all to the right
		float engineTorqueRatio = 1.0f;         // this axle's share of the engine torque (RWD: rear 1, front 0)
		float limitedSlipRatio = 1.4f;          // fast/slow wheel speed at which all torque goes to the slow wheel; FLT_MAX = open
	};

	struct VehicleAntiRollBar
	{
		int leftWheel = -1;
		int rightWheel = -1;
		float stiffness = 1000.0f;              // N per m of compression difference
	};

	struct VehicleSettings
	{
		std::vector<VehicleWheelSettings> wheels;
		VehicleEngineSettings engine;
		VehicleTransmissionSettings transmission;
		std::vector<VehicleDifferentialSettings> differentials;
		std::vector<VehicleAntiRollBar> antiRollBars;
		float dragCoefficient = 0.4f;           // F = -c |v| v
		float downforceCoefficient = 0.0f;      // F = -up * c v^2
		float lowSpeed = 2.0f;                  // m/s: below this the tyres blend to a velocity-damping (bilateral) model
		int tyreSubsteps = 8;                   // wheel / tyre loop substeps per physics step (wheel spin is stiff)
		bool frictionEllipse = true;            // combined slip: throttle eats cornering grip (power oversteer)
		float yawDampingAssist = 0.0f;          // N m per rad/s of yaw (arcade assist, applied as torque)
		float counterSteerAssist = 0.0f;        // 0..1: steer the front wheels toward the direction of travel
	};

	// A raycast car (GODOT_PHYSICS_AND_FOLIAGE_REFERENCE A13 + A15, with Jolt's drivetrain from A14.5).
	//   - The chassis is an ordinary RigidBody; each wheel is a ray down from its hard point (A13 step 1).
	//   - Suspension is Godot's spring-damper scaled by chassis mass, push only (A13 step 2), plus anti-roll bars.
	//   - Tyres use slip: slip ratio and slip angle into Pacejka curves, combined with a friction ellipse (A15.2-15.4).
	//   - Every wheel spins on its own (omega integrated with drive, brake, road torque), so wheelspin, lock-up and
	//     handbrake turns happen (A15.5); the engine, clutch and driven wheels are solved implicitly in substeps (A14.5).
	//   - Forces go to the chassis as impulses at the contact points before the rigid-body solve (A15.9).
	// Use with a PhysicsWorld (AttachToWorld: runs as a step listener) or call Step yourself before the chassis update.
	class RaycastVehicle
	{
	public:
		typedef std::function<bool( const v3df& from, const v3df& direction, float maxDistance, RayHit& hit )> RayCastFunction;

		RaycastVehicle( const std::shared_ptr<RigidBody>& chassis, const VehicleSettings& settings );
		~RaycastVehicle();

		// Runs Step every physics step of `world`, ray-casting against everything except `chassisBodyId`.
		void AttachToWorld( PhysicsWorld* world, int chassisBodyId );
		void Detach();

		// throttle/forward -1..1 (negative = reverse in auto mode), steer -1 (left) .. 1 (right), brake and handbrake 0..1.
		void SetDriverInput( float forward, float steer, float brake, float handBrake );
		// Manual gearbox: -1 = reverse, 0 = neutral, 1.. = forward gears.
		void SetGear( int gear );

		void Step( float dt, const RayCastFunction& rayCast );

		int GetWheelCount() const { return (int)_wheels.size(); }
		const VehicleWheelState& GetWheel( int i ) const { return _wheels[i]; }
		const VehicleWheelSettings& GetWheelSettings( int i ) const { return _settings.wheels[i]; }
		// Wheel centre and orientation (steer + spin) in world space, for drawing.
		Xform GetWheelTransform( int i ) const;

		float GetEngineRpm() const noexcept { return _engineOmega * 60.0f / ( 2.0f * 3.14159265f ); }
		int GetGear() const noexcept { return _gear; }
		float GetForwardSpeed() const;          // m/s along the chassis nose
		RigidBody& GetChassis() { return *_chassis; }
		VehicleSettings& GetSettings() { return _settings; }

	private:
		void CastWheel( int i, const RayCastFunction& rayCast );
		void UpdateSuspension( float dt );
		void UpdateTransmission( float dt, float forwardSpeed );
		void ComputeDriveWeights( std::vector<float>& weight, std::vector<float>& ratio ) const;
		void UpdateTyres( float dt );

		std::shared_ptr<RigidBody> _chassis;
		VehicleSettings _settings;
		std::vector<VehicleWheelState> _wheels;

		float _forward, _steer, _brake, _handBrake;
		float _throttle;                // after auto-reverse logic
		float _brakeInput;
		int _gear;                      // -1 reverse, 0 neutral, 1.. forward
		float _engineOmega;
		float _shiftTimer;              // > 0 while the clutch is open for a gear change
		float _clutchRelease;           // 0..1 clutch engagement after a change
		float _previousRpm;

		PhysicsWorld* _world;
		int _listenerId;
		int _chassisBodyId;
	};
}

#endif
