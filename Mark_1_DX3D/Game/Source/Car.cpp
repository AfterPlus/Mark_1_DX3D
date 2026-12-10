#include "Car.h"

using Physics::v3df;

// ---- Tuning (SI units). Change these while playing. ----------------------------------------------------------
static const float MASS = 1200.0f;                  // kg
static const float INERTIA_HALF_WIDTH = 0.9f;       // box the inertia tensor is taken from (a 4 m car: quick to rotate)
static const float INERTIA_HALF_HEIGHT = 0.5f;
static const float INERTIA_HALF_LENGTH = 2.0f;
static const float CENTER_OF_MASS_HEIGHT = 0.55f;   // above the car's origin (= the ground at rest). Lower = less body roll.

// Collision box of the chassis, the size the car is drawn (the posts hit what the player sees). Its bottom stays clear
// of the ground; the wheels carry the car.
static const float BODY_HALF_WIDTH = 1.3f;
static const float BODY_HALF_HEIGHT = 0.45f;
static const float BODY_HALF_LENGTH = 2.9f;
static const float BODY_CENTER_HEIGHT = 1.05f;

// Wheels: hard points in chassis space (x right, y up, z forward).
static const float WHEEL_TRACK_HALF = 1.05f;
static const float WHEEL_FRONT_Z = 1.75f;
static const float WHEEL_REAR_Z = -1.65f;
static const float WHEEL_RADIUS = 0.34f;
static const float HARD_POINT_HEIGHT = 0.59f;       // = suspension length at rest load + radius, so the origin sits on the ground

// Suspension (per kg of chassis mass, Godot's convention). Sag at rest = g / (4 * stiffness) = 5 cm.
static const float SUSPENSION_STIFFNESS = 45.0f;
static const float SUSPENSION_REST = 0.30f;
static const float SUSPENSION_TRAVEL = 0.18f;
static const float DAMPING_COMPRESSION = 2.6f;      // under-damped a little, so the body visibly settles after a bump
static const float DAMPING_RELAXATION = 3.4f;
static const float ANTI_ROLL_FRONT = 12000.0f;      // N per m of left / right compression difference
static const float ANTI_ROLL_REAR = 14000.0f;       // stiffer rear: the rear lets go first, which is what makes it drift

// Tyres. Grip is the friction coefficient; the surface under the wheel multiplies it (grass = 0.45).
static const float GRIP_FRONT = 1.25f;
static const float GRIP_REAR = 1.35f;
static const float BRAKE_TORQUE_FRONT = 1300.0f;    // N m per wheel
static const float BRAKE_TORQUE_REAR = 800.0f;
static const float HANDBRAKE_TORQUE = 3000.0f;      // rear only: enough to lock the wheels -> the rear slides
static const float STEER_MAX_ANGLE = 0.55f;         // rad of front wheel angle at walking speed

// Engine and drivetrain.
static const float ENGINE_PEAK_TORQUE = 380.0f;     // N m
static const float ENGINE_IDLE_RPM = 1000.0f;
static const float ENGINE_MAX_RPM = 7000.0f;
static const float FINAL_RATIO = 3.9f;
static const float SHIFT_UP_RPM = 6200.0f;
static const float SHIFT_DOWN_RPM = 2600.0f;
static const float LIMITED_SLIP_RATIO = 1.6f;

// Aero and assists.
static const float AIR_DRAG = 0.9f;                 // N per (m/s)^2
static const float DOWNFORCE = 0.6f;                // N per (m/s)^2: a little more grip at speed
static const float YAW_DAMPING_ASSIST = 1500.0f;    // N m per rad/s: stops a slide from turning into a spin too easily
static const float COUNTER_STEER_ASSIST = 0.25f;    // the front wheels lean toward the direction of travel in a slide

// Steering feel.
static const float STEER_LOCK_ACCEL = 15.0f;        // m/s^2: full steering at any speed asks for about this much cornering
static const float DRIFT_STEER_GAIN = 1.2f;         // extra lock allowed per radian of slide angle (to counter-steer)
static const float STEER_RATE = 7.0f;               // how quickly the wheel follows the keys (1/s)
static const float STEER_RETURN_RATE = 14.0f;       // ...and how quickly it returns to centre
static const float STEER_SLIP_ALLOWANCE = 0.09f;    // rad of extra lock at every speed: a tyre only makes its cornering force at
                                                    // a slip angle (peak ~10 deg), so the geometric angle alone is not enough
static const float SLIP_SPEED_SMOOTHING = 2.0f;     // m/s, keeps the slip angle read-out calm at walking speed

// Traction control: past this rear slip ratio the throttle is eased off (some wheelspin is left for power slides).
static const float TRACTION_SLIP_START = 0.25f;
static const float TRACTION_SLIP_RANGE = 0.5f;
static const float TRACTION_MIN_THROTTLE = 0.4f;

// Walls beside the road (invisible, as before).
static const float ROAD_SHOULDER = 8.0f;
static const float WALL_RESTITUTION = 0.3f;
static const float WALL_SCRUB = 0.92f;

Car::Car()
{
    m_world = nullptr;
    m_road = nullptr;
    m_bodyId = -1;
    m_listenerId = -1;
    m_heading = 0.0f;
    m_forwardSpeed = 0.0f;
    m_slipAngle = 0.0f;
    m_steer = 0.0f;
    m_s = 0.0f;
    m_d = 0.0f;
    m_offRoad = false;
    m_grounded = false;
    m_wallHit = false;
}

Car::~Car()
{
    Shutdown();
}

void Car::Initialize(Physics::PhysicsWorld* world, const Road* road)
{
    Physics::Matrix3 tensor;
    Physics::Xform local;
    Physics::PhysicsMaterial material;

    Shutdown();

    m_world = world;
    m_road = road;

    m_transform = std::make_shared<Physics::Transform>();
    m_body = std::make_shared<Physics::RigidBody>(m_transform);

    m_body->SetMass(MASS);
    tensor.SetBlockInertiaTensor(v3df(INERTIA_HALF_WIDTH, INERTIA_HALF_HEIGHT, INERTIA_HALF_LENGTH), MASS);
    m_body->SetInertiaTensor(tensor);
    m_body->SetDamping(0.0f, 0.0f);
    m_body->SetCanSleep(false);
    m_body->SetContinuousCollisionDetection(true);

    material.friction = 0.4f;       // the body sliding along a post
    material.bounce = 0.1f;
    m_body->SetMaterial(material);

    m_bodyId = m_world->AddBody(m_body);

    // Box only for collisions: mass and inertia stay what is set above.
    local.origin = v3df(0.0f, BODY_CENTER_HEIGHT, 0.0f);
    m_world->AddShape(m_bodyId, std::make_shared<Physics::BoxShape>(v3df(BODY_HALF_WIDTH, BODY_HALF_HEIGHT, BODY_HALF_LENGTH)), local, false);
    m_body->SetCenterOfMassLocal(v3df(0.0f, CENTER_OF_MASS_HEIGHT, 0.0f));

    CreateVehicle();

    // The vehicle runs inside every physics step, before forces are integrated (A15.9).
    m_listenerId = m_world->AddStepListener([this](float dt)
    {
        if(m_vehicle)
        {
            m_vehicle->Step(dt, [this](const v3df& from, const v3df& direction, float maxDistance, Physics::RayHit& hit)
            {
                return CastWheelRay(from, direction, maxDistance, hit);
            });
        }
    });

    Reset(0.0f, 0.0f, 0.0f);
}

void Car::Shutdown()
{
    if(m_world)
    {
        if(m_listenerId >= 0)
        {
            m_world->RemoveStepListener(m_listenerId);
        }

        if(m_bodyId >= 0)
        {
            m_world->RemoveBody(m_bodyId);
        }
    }

    m_vehicle.reset();
    m_body.reset();
    m_transform.reset();
    m_listenerId = -1;
    m_bodyId = -1;
    m_world = nullptr;
}

void Car::CreateVehicle()
{
    Physics::VehicleSettings settings;
    Physics::VehicleWheelSettings wheel;
    Physics::VehicleDifferentialSettings differential;
    Physics::VehicleAntiRollBar bar;
    const float xs[4] = { -WHEEL_TRACK_HALF, WHEEL_TRACK_HALF, -WHEEL_TRACK_HALF, WHEEL_TRACK_HALF };
    const float zs[4] = { WHEEL_FRONT_Z, WHEEL_FRONT_Z, WHEEL_REAR_Z, WHEEL_REAR_Z };
    int i;

    // Wheels 0 / 1 = front left / right (steered), 2 / 3 = rear left / right (driven, handbrake).
    for(i=0; i<4; i++)
    {
        bool front = i < 2;

        wheel = Physics::VehicleWheelSettings();
        wheel.connectionPoint = v3df(xs[i], HARD_POINT_HEIGHT, zs[i]);
        wheel.radius = WHEEL_RADIUS;
        wheel.suspensionRestLength = SUSPENSION_REST;
        wheel.suspensionTravel = SUSPENSION_TRAVEL;
        wheel.suspensionStiffness = SUSPENSION_STIFFNESS;
        wheel.dampingCompression = DAMPING_COMPRESSION;
        wheel.dampingRelaxation = DAMPING_RELAXATION;
        wheel.maxSuspensionForce = 25000.0f;
        wheel.rollInfluence = 0.35f;
        wheel.steering = front;
        wheel.maxSteerAngle = front ? STEER_MAX_ANGLE : 0.0f;
        wheel.maxBrakeTorque = front ? BRAKE_TORQUE_FRONT : BRAKE_TORQUE_REAR;
        wheel.maxHandBrakeTorque = front ? 0.0f : HANDBRAKE_TORQUE;
        wheel.grip = front ? GRIP_FRONT : GRIP_REAR;
        wheel.inertia = 1.0f;
        settings.wheels.push_back(wheel);
    }

    settings.engine.maxTorque = ENGINE_PEAK_TORQUE;
    settings.engine.minRpm = ENGINE_IDLE_RPM;
    settings.engine.maxRpm = ENGINE_MAX_RPM;
    settings.engine.inertia = 0.25f;
    settings.engine.normalizedTorque.Clear();
    settings.engine.normalizedTorque.AddPoint(0.00f, 0.35f);
    settings.engine.normalizedTorque.AddPoint(0.14f, 0.55f);
    settings.engine.normalizedTorque.AddPoint(0.30f, 0.80f);
    settings.engine.normalizedTorque.AddPoint(0.50f, 1.00f);
    settings.engine.normalizedTorque.AddPoint(0.70f, 0.97f);
    settings.engine.normalizedTorque.AddPoint(0.85f, 0.85f);
    settings.engine.normalizedTorque.AddPoint(1.00f, 0.60f);

    settings.transmission.mode = Physics::TransmissionMode::Auto;
    settings.transmission.gearRatios = { 3.6f, 2.2f, 1.55f, 1.15f, 0.92f, 0.76f };
    settings.transmission.reverseGearRatios = { -3.2f };
    settings.transmission.switchTime = 0.18f;
    settings.transmission.clutchReleaseTime = 0.2f;
    settings.transmission.shiftUpRpm = SHIFT_UP_RPM;
    settings.transmission.shiftDownRpm = SHIFT_DOWN_RPM;
    settings.transmission.clutchStrength = 20.0f;

    differential.leftWheel = 2;
    differential.rightWheel = 3;
    differential.differentialRatio = FINAL_RATIO;
    differential.limitedSlipRatio = LIMITED_SLIP_RATIO;
    settings.differentials.push_back(differential);

    bar.leftWheel = 0;
    bar.rightWheel = 1;
    bar.stiffness = ANTI_ROLL_FRONT;
    settings.antiRollBars.push_back(bar);
    bar.leftWheel = 2;
    bar.rightWheel = 3;
    bar.stiffness = ANTI_ROLL_REAR;
    settings.antiRollBars.push_back(bar);

    settings.dragCoefficient = AIR_DRAG;
    settings.downforceCoefficient = DOWNFORCE;
    settings.yawDampingAssist = YAW_DAMPING_ASSIST;
    settings.counterSteerAssist = COUNTER_STEER_ASSIST;

    m_vehicle.reset(new Physics::RaycastVehicle(m_body, settings));
}

void Car::Reset(float x, float z, float heading, float speed, float s)
{
    float ground;

    if(!m_body)
    {
        return;
    }

    m_s = s;
    m_d = 0.0f;
    ground = m_road ? m_road->GetSurfaceHeight(s, 0.0f) : 0.0f;

    m_body->SetOrientation(cosf(heading * 0.5f), 0.0f, sinf(heading * 0.5f), 0.0f);
    m_body->SetPosition(x, ground + 0.05f, z);
    m_body->SetVelocity(sinf(heading) * speed, 0.0f, cosf(heading) * speed);
    m_body->SetRotation(0.0f, 0.0f, 0.0f);
    m_body->ResetForces();
    m_body->CalculateDerivedData();

    if(m_world)
    {
        m_world->BodyMoved(m_bodyId);
        m_world->WakeUp(m_bodyId);
    }

    // A fresh drivetrain: wheels spinning at the starting speed's rate are rebuilt from scratch on the next step.
    CreateVehicle();

    m_steer = 0.0f;
    m_wallHit = false;

    ReadState();
}

// Wheel rays hit whatever the world has under them (terrain, loose posts). The terrain's surface type comes from where
// the hit is relative to the road: asphalt on it, grass beside it.
bool Car::CastWheelRay(const v3df& from, const v3df& direction, float maxDistance, Physics::RayHit& hit)
{
    RoadProjection projection;

    if(!m_world->RayCast(from, direction, maxDistance, hit, m_bodyId))
    {
        return false;
    }

    if(m_road && hit.body && hit.body->GetMode() == Physics::BodyMode::Static)
    {
        projection = m_road->Project(hit.position.x, hit.position.z, m_s);
        hit.material.surface = fabsf(projection.d) > ROAD_HALF_WIDTH ? Physics::SurfaceType::Grass : Physics::SurfaceType::Asphalt;
    }

    return true;
}

void Car::SetControls(float dt, const CarControls& controls)
{
    float blend, speed, lock, steerInput, forward;

    if(!m_vehicle)
    {
        return;
    }

    speed = m_body->GetVelocity().magnitude();

    // The steering wheel eases toward the keys.
    blend = ((fabsf(controls.steer) < fabsf(m_steer)) ? STEER_RETURN_RATE : STEER_RATE) * dt;
    m_steer += (controls.steer - m_steer) * fminf(1.0f, blend);

    // A fixed wheel angle would ask for hugely more cornering at 40 m/s than at 10 (force ~ angle * speed^2), so the
    // lock shrinks with speed squared; in a slide it may open up to the slide angle, so you can counter-steer.
    lock = STEER_LOCK_ACCEL * (WHEEL_FRONT_Z - WHEEL_REAR_Z) / fmaxf(speed * speed, 1.0f) + STEER_SLIP_ALLOWANCE;
    lock = fmaxf(lock, DRIFT_STEER_GAIN * fabsf(m_slipAngle));
    lock = fminf(lock, STEER_MAX_ANGLE);
    steerInput = m_steer * lock / STEER_MAX_ANGLE;

    // S brakes while rolling forward and reverses once stopped (the vehicle's auto gearbox picks reverse).
    forward = controls.throttle;

    // Traction control (off while the handbrake is held: then the rear is meant to slide).
    if(forward > 0.0f && controls.handbrake <= 0.0f)
    {
        float slip = fmaxf(m_vehicle->GetWheel(2).slipRatio, m_vehicle->GetWheel(3).slipRatio);
        float cut = (slip - TRACTION_SLIP_START) / TRACTION_SLIP_RANGE;

        forward *= 1.0f - (1.0f - TRACTION_MIN_THROTTLE) * fmaxf(0.0f, fminf(1.0f, cut));
    }
    if(controls.brake > 0.0f && m_forwardSpeed < 1.0f && controls.throttle <= 0.0f)
    {
        forward = -controls.brake;
    }

    m_vehicle->SetDriverInput(forward, steerInput, forward < 0.0f ? 0.0f : controls.brake, controls.handbrake);
}

void Car::AfterPhysics()
{
    if(!m_body)
    {
        return;
    }

    ApplyWalls();
    ReadState();
}

// Reads the body into plain numbers: heading, speed along the nose, slip angle, where the car is on the road.
void Car::ReadState()
{
    v3df velocity, forward, position;
    RoadProjection projection;
    float sideways;
    int i;

    velocity = m_body->GetVelocity();
    velocity.y = 0.0f;

    forward = m_body->GetDirectionInWorldSpace(v3df(0.0f, 0.0f, 1.0f));
    forward.y = 0.0f;
    forward = forward.normalize();

    m_heading = atan2f(forward.x, forward.z);
    m_forwardSpeed = velocity.dot(forward);

    // Sideways speed in the car's frame; the right-hand side of the nose is (cos h, -sin h).
    sideways = velocity.x * forward.z - velocity.z * forward.x;
    m_slipAngle = atan2f(sideways, fabsf(m_forwardSpeed) + SLIP_SPEED_SMOOTHING);

    position = m_body->GetPosition();
    if(m_road)
    {
        projection = m_road->Project(position.x, position.z, m_s);
        m_s = projection.s;
        m_d = projection.d;
    }

    m_offRoad = fabsf(m_d) > ROAD_HALF_WIDTH;

    m_grounded = false;
    if(m_vehicle)
    {
        for(i=0; i<m_vehicle->GetWheelCount(); i++)
        {
            m_grounded = m_grounded || m_vehicle->GetWheel(i).inContact;
        }
    }
}

// Keeps the car between the walls beside the road: pushed back, and the velocity bounced off the wall.
void Car::ApplyWalls()
{
    RoadProjection projection;
    RoadPoint center;
    v3df position, velocity, right;
    float limit, penetration, normalSpeed, d;

    if(!m_road)
    {
        return;
    }

    position = m_body->GetPosition();
    projection = m_road->Project(position.x, position.z, m_s);
    d = projection.d;

    limit = ROAD_HALF_WIDTH + ROAD_SHOULDER;

    if(fabsf(d) <= limit)
    {
        return;
    }

    center = m_road->GetPoint(projection.s);
    right = v3df(cosf(center.heading), 0.0f, -sinf(center.heading));

    penetration = (d > 0.0f) ? (d - limit) : (d + limit);
    m_body->SetPosition(position.x - right.x * penetration, position.y, position.z - right.z * penetration);

    velocity = m_body->GetVelocity();
    normalSpeed = velocity.dot(right);

    if((d > 0.0f && normalSpeed > 0.0f) || (d < 0.0f && normalSpeed < 0.0f))
    {
        velocity.AddScaledVector(right, -(1.0f + WALL_RESTITUTION) * normalSpeed);
        velocity *= WALL_SCRUB;
        m_body->SetVelocity(velocity);
        m_wallHit = true;
    }

    m_body->CalculateDerivedData();
    m_world->BodyMoved(m_bodyId);
}

XMFLOAT3 Car::GetPosition() const
{
    v3df position = m_body->GetPosition();

    return XMFLOAT3(position.x, 0.0f, position.z);
}

float Car::GetHeight() const
{
    return m_body->GetPosition().y;
}

XMFLOAT4 Car::GetOrientation() const
{
    Physics::Quaternion q = m_body->GetOrientation();

    return XMFLOAT4(q.i, q.j, q.k, q.r);
}

float Car::GetSteerAngle() const
{
    return m_vehicle ? 0.5f * (m_vehicle->GetWheel(0).steerAngle + m_vehicle->GetWheel(1).steerAngle) : 0.0f;
}

float Car::GetRearSkid() const
{
    float skid;

    if(!m_vehicle)
    {
        return 0.0f;
    }

    skid = 1.0f - 0.5f * (m_vehicle->GetWheel(2).skidInfo + m_vehicle->GetWheel(3).skidInfo);

    return skid < 0.0f ? 0.0f : (skid > 1.0f ? 1.0f : skid);
}

float Car::GetRpm() const
{
    return m_vehicle ? m_vehicle->GetEngineRpm() : 0.0f;
}

int Car::GetGear() const
{
    return m_vehicle ? m_vehicle->GetGear() : 0;
}
