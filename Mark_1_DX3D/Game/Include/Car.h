#pragma once

#include <memory>
#include <math.h>
#include <directxmath.h>
#include "Physics/PhysicsFramework.h"
#include "Road.h"

using namespace DirectX;

struct CarControls
{
    float throttle;     // 0..1
    float brake;        // 0..1
    float steer;        // -1 (left) .. +1 (right)
    float handbrake;    // 0..1
};

// The player's car: a chassis RigidBody in the game's Physics::PhysicsWorld, carried by a Physics::RaycastVehicle.
//   - Four wheels cast rays down at the ground (the terrain heightfield, and loose fence posts): spring-damper
//     suspension holds the chassis up, so it pitches when you brake / accelerate and rolls in the bends.
//   - Each wheel spins on its own: Pacejka tyre curves turn slip ratio / slip angle into forces, a friction ellipse
//     makes throttle eat cornering grip (power oversteer), the handbrake locks the rear wheels.
//   - Engine -> clutch -> 6-speed automatic gearbox -> limited-slip differential on the rear axle.
//   - The surface under each wheel sets its grip: asphalt on the road, grass beside it.
//   - The chassis box collides with the fence posts through the world's solver.
// The road is used to know where the car is on it (s, d), for the surface type and for the walls beside it.
class Car
{
public:
    Car();
    ~Car();

    // The world the car lives in, and the road (for the surface type and the walls). Call once before Reset.
    void Initialize(Physics::PhysicsWorld* world, const Road* road);
    void Shutdown();

    // s = distance along the road the car is placed at (the road search starts there).
    void Reset(float x, float z, float heading, float speed = 0.0f, float s = 0.0f);

    // Before the world step: driver input (steering is eased and limited with speed).
    void SetControls(float dt, const CarControls& controls);
    // After the world step: walls beside the road, and the read-outs below.
    void AfterPhysics();

    XMFLOAT3 GetPosition() const;
    float GetHeight() const;                                    // height of the car's base (its origin, on the ground at rest)
    bool IsGrounded() const { return m_grounded; }
    float GetHeading() const { return m_heading; }              // radians, 0 = +Z, + = toward +X
    float GetSpeed() const { return m_forwardSpeed; }           // m/s along the nose
    float GetSlipAngle() const { return m_slipAngle; }          // angle between the nose and the direction of travel, radians (+ = moving right of the nose)
    float GetSteerAngle() const;                                // front wheel angle, radians
    float GetS() const { return m_s; }                          // distance along the road
    float GetD() const { return m_d; }                          // sideways offset from the road centre (+ = right)
    bool IsOffRoad() const { return m_offRoad; }
    float GetRearSkid() const;                                  // 0 = rear tyres gripping .. 1 = fully sliding (spin / lock / drift)

    // Full chassis orientation (with suspension pitch / roll) for drawing.
    XMFLOAT4 GetOrientation() const;

    // Powertrain read-outs (HUD / engine sound later).
    float GetRpm() const;
    int GetGear() const;

    int GetBodyId() const { return m_bodyId; }
    const Physics::RaycastVehicle* GetVehicle() const { return m_vehicle.get(); }

    // True once after the car bounced off a wall (the game uses it to end a drift chain).
    bool ConsumeWallHit() { bool hit = m_wallHit; m_wallHit = false; return hit; }

private:
    void CreateVehicle();
    void ApplyWalls();
    void ReadState();
    bool CastWheelRay(const Physics::v3df& from, const Physics::v3df& direction, float maxDistance, Physics::RayHit& hit);

private:
    Physics::PhysicsWorld* m_world;     // not owned
    const Road* m_road;                 // not owned
    std::shared_ptr<Physics::Transform> m_transform;
    std::shared_ptr<Physics::RigidBody> m_body;
    std::unique_ptr<Physics::RaycastVehicle> m_vehicle;
    int m_bodyId;
    int m_listenerId;

    float m_heading;
    float m_forwardSpeed;
    float m_slipAngle;
    float m_steer;          // smoothed steering input, -1..1
    float m_s, m_d;
    bool m_offRoad;
    bool m_grounded;
    bool m_wallHit;
};
