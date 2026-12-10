#pragma once
#ifndef PHYSICS_BODYPAIR_H
#define PHYSICS_BODYPAIR_H

#include "../RigidBody.h"
#include "NarrowPhase.h"

namespace Physics
{
	class BodyPair;

	// Solver tuning, Godot's defaults (A12).
	struct SolverSettings
	{
		int iterations = 16;                    // PGS iterations per island
		float contactRecycleRadius = 0.01f;     // m: a new point this close to an old one keeps its impulses (warm start)
		float contactMaxSeparation = 0.05f;     // m: contacts drifting further apart than this are dropped
		float contactMaxPenetration = 0.01f;    // m: "slop", overlap allowed before position correction starts
		float contactBias = 0.8f;               // Baumgarte factor for the split-impulse position correction
		float maxBiasRotation = 3.14159265f / 8.0f;     // per step, cap on angular position correction
		float minVelocity = 0.0001f;            // friction early-out
	};

	// One collision shape placed on a body.
	struct BodyShape
	{
		std::shared_ptr<Shape> shape;
		Xform local;            // shape -> body
		int proxy = -1;         // broadphase proxy
		AABB aabb;              // world box this step
	};

	// The world's record of a body: the body itself, its shapes and the pairs it is in.
	struct WorldBody
	{
		std::shared_ptr<RigidBody> body;
		std::vector<BodyShape> shapes;
		uint32_t layer = 1;
		uint32_t mask = 0xffffffff;
		void* userData = nullptr;
		int id = -1;
		int island = -1;
		std::vector<BodyPair*> pairs;

		Xform ShapeXform( int shape ) const { return body->GetXform() * shapes[shape].local; }
	};

	// One contact point of a pair (A6).
	struct ContactPoint
	{
		v3df localA, localB;        // contact point in each body's rotation-only frame (point - origin, unrotated)
		v3df normal;                // world, from A toward B
		float accNormalImpulse = 0.0f;
		v3df accTangentImpulse;
		float accBiasImpulse = 0.0f;
		float accBiasImpulseCenterOfMass = 0.0f;
		float massNormal = 0.0f;
		float bias = 0.0f;
		float bounce = 0.0f;
		float depth = 0.0f;
		v3df rA, rB;
		bool active = false;
		bool used = false;
	};

	// Godot's GodotBodyPair3D: the contact constraint between one shape of A and one shape of B. It lives as long as the
	// two shapes' broadphase boxes overlap, which is what lets impulses be warm started from step to step.
	class BodyPair
	{
	public:
		static const int MaxContacts = 4;

		BodyPair( WorldBody* a, int shapeA, WorldBody* b, int shapeB );

		// A5/A6/A10: drop stale contacts, run the narrow phase (or the CCD test if nothing touches). True if touching.
		bool Setup( float dt, const SolverSettings& settings );
		// A7 step 1: effective masses, bias, warm start, restitution target. True if any contact is active.
		bool PreSolve( float dt, const SolverSettings& settings );
		// A7 step 2: one PGS iteration (bias, normal, friction).
		void Solve( float dt, const SolverSettings& settings );

		WorldBody* GetA() const noexcept { return _a; }
		WorldBody* GetB() const noexcept { return _b; }
		int GetShapeA() const noexcept { return _shapeA; }
		int GetShapeB() const noexcept { return _shapeB; }
		int GetContactCount() const noexcept { return _contactCount; }
		const ContactPoint& GetContact( int i ) const { return _contacts[i]; }
		v3df GetContactWorldA( int i ) const;
		v3df GetContactWorldB( int i ) const;
		bool IsColliding() const noexcept { return _collided; }

	private:
		void ValidateContacts( const SolverSettings& settings );
		void ContactAdded( const v3df& pointA, const v3df& pointB, const v3df& normal, const SolverSettings& settings );
		bool TestCcd( WorldBody* mover, int moverShape, WorldBody* other, int otherShape, float dt );

		WorldBody* _a;
		WorldBody* _b;
		int _shapeA;
		int _shapeB;
		ContactPoint _contacts[MaxContacts];
		int _contactCount;
		bool _collided;
	};
}

#endif
