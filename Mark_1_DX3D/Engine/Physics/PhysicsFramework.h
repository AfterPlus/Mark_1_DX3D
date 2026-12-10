#pragma once
#ifndef PHYSICSFRAMEWORK_H
#define PHYSICSFRAMEWORK_H

// Umbrella header for the Physics module.
//
// Everything lives in namespace Physics and depends only on the C++ standard library and DirectXMath.
// The rigid-body world, contact solver and vehicle follow Godot's design (see GODOT_PHYSICS_AND_FOLIAGE_REFERENCE,
// Part A): sequential impulses with warm starting and split-impulse position correction, persistent contact manifolds
// of up to 4 points, a dynamic AABB tree broadphase, islands and sleeping, and a raycast vehicle with a slip-based tyre
// model, independently spinning wheels and a drivetrain.
//
// Source files (relative to Mark_1_DX3D\Engine\Physics):
//   ParticleModel.cpp  Particle.cpp  RigidBody.cpp  PhysicsWorld.cpp
//   Collisions\Shapes.cpp  Collisions\NarrowPhase.cpp  Collisions\BroadPhaseBVH.cpp  Collisions\BodyPair.cpp
//   Vehicle\RaycastVehicle.cpp
// Include:  #include "Physics/PhysicsFramework.h"
//
// A body on its own (no collisions):
//   auto body = std::make_shared<Physics::RigidBody>( std::make_shared<Physics::Transform>() );
//   body->SetGravity( 0.0f, -9.81f, 0.0f );
//   body->Update( dt );                        // one step: forces -> velocity -> position
//
// A world (collisions, stacking, resting contact):
//   Physics::PhysicsWorld world;               // 60 Hz fixed step, gravity 9.8, 16 solver iterations
//   int id = world.AddBody( body );
//   world.AddShape( id, std::make_shared<Physics::BoxShape>( Physics::v3df( 0.5f, 0.5f, 0.5f ) ) );
//   world.Update( frameDt );
//
// A car:
//   Physics::VehicleSettings settings;  ...wheels, differentials...
//   Physics::RaycastVehicle car( chassisBody, settings );
//   car.AttachToWorld( &world, chassisId );
//   car.SetDriverInput( throttle, steer, brake, handbrake );   then world.Update( frameDt )

#include "Math/Vector.h"
#include "Math/Quaternion.h"
#include "Math/Matrix3.h"
#include "Math/Matrix4.h"
#include "Math/Basis.h"
#include "Transform.h"
#include "PhysicsMaterial.h"
#include "ParticleModel.h"
#include "RigidBody.h"
#include "Particle.h"
#include "Collisions/Shapes.h"
#include "Collisions/NarrowPhase.h"
#include "Collisions/BroadPhaseBVH.h"
#include "Collisions/BodyPair.h"
#include "PhysicsWorld.h"
#include "Vehicle/RaycastVehicle.h"

#endif
