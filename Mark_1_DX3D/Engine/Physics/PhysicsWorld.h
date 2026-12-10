#pragma once
#ifndef PHYSICS_WORLD_H
#define PHYSICS_WORLD_H

#include "RigidBody.h"
#include "Collisions/Shapes.h"
#include "Collisions/BroadPhaseBVH.h"
#include "Collisions/BodyPair.h"

namespace Physics
{
	struct RayHit
	{
		v3df position;
		v3df normal;
		float distance = 0.0f;
		int bodyId = -1;
		int shapeIndex = -1;
		RigidBody* body = nullptr;
		PhysicsMaterial material;       // the collider's material (vehicle tyres read material.surface)
	};

	// A contact for debug drawing (A16 item 12).
	struct DebugContact
	{
		v3df pointA, pointB, normal;
		float depth, normalImpulse;
	};

	// A physics world in the style of Godot's GodotSpace3D + GodotStep3D (GODOT_PHYSICS_AND_FOLIAGE_REFERENCE Part A).
	//
	// Each fixed step runs, in this order:
	//   step listeners (vehicles: wheel rays, tyre forces)       -> A14/A15
	//   IntegrateForces on every awake body (gravity, damping)    -> A4
	//   broadphase update (dynamic AABB tree, persistent pairs)   -> A5
	//   pair setup: drop stale contacts, narrow phase, CCD        -> A5, A6, A10
	//   islands of awake bodies joined by contacts                -> A11
	//   pre-solve (warm start) and PGS iterations per island      -> A7, A8
	//   IntegrateVelocities (positions last, about the COM)       -> A9
	//   sleep: an island sleeps when all its bodies are slow      -> A11
	//
	// Typical use:
	//   Physics::PhysicsWorld world;
	//   int ground = world.AddBody( groundBody );   groundBody->SetMode( BodyMode::Static );
	//   world.AddShape( ground, std::make_shared<PlaneShape>( v3df( 0, 1, 0 ), 0.0f ) );
	//   int box = world.AddBody( boxBody );
	//   world.AddShape( box, std::make_shared<BoxShape>( v3df( 0.5f, 0.5f, 0.5f ) ) );   // also sets COM and inertia
	//   every frame: world.Update( frameDt );   then read boxBody->GetPosition() / GetOrientation()
	class PhysicsWorld
	{
	public:
		PhysicsWorld();
		~PhysicsWorld();

		// bodies
		int AddBody( const std::shared_ptr<RigidBody>& body, uint32_t layer = 1, uint32_t mask = 0xffffffff, void* userData = nullptr );
		void RemoveBody( int bodyId );
		RigidBody* GetBody( int bodyId ) const;
		void* GetBodyUserData( int bodyId ) const;
		// Adds a shape placed at `local` on the body. With updateMass, the body's centre of mass and inertia are
		// recomputed from all its shapes (A3); its mass stays what you set.
		int AddShape( int bodyId, const std::shared_ptr<Shape>& shape, const Xform& local = Xform(), bool updateMass = true );
		// A3: mass spread over the shapes by volume, COM = mass-weighted shape origins, inertia with the parallel-axis term.
		void UpdateMassProperties( int bodyId );
		// Call after teleporting a body (SetPosition / SetOrientation) so the broadphase and contacts follow.
		void BodyMoved( int bodyId );
		void WakeUp( int bodyId );

		// stepping
		void SetTickRate( int ticksPerSecond ) { _fixedDt = 1.0f / (float)( ticksPerSecond > 0 ? ticksPerSecond : 60 ); }
		float GetFixedDt() const noexcept { return _fixedDt; }
		void SetMaxStepsPerFrame( int steps ) { _maxSteps = steps; }
		// Runs as many fixed steps as the elapsed time allows (at most max steps). Returns how many ran.
		int Update( float frameDt );
		// Leftover time / fixed step, for interpolating rendering between the last two steps.
		float GetInterpolationAlpha() const noexcept { return _accumulator / _fixedDt; }
		// Exactly one step.
		void Step( float dt );

		// Called at the start of every step, before forces are integrated (vehicles hook in here). Returns an id.
		int AddStepListener( const std::function<void( float dt )>& listener );
		void RemoveStepListener( int id );

		// settings
		void SetGravity( const v3df& gravity ) noexcept { _gravity = gravity; }
		v3df GetGravity() const noexcept { return _gravity; }
		void SetDefaultDamping( float linear, float angular ) noexcept { _defaultLinearDamp = linear; _defaultAngularDamp = angular; }
		SolverSettings& GetSolverSettings() noexcept { return _settings; }
		void SetBroadphaseMargin( float margin ) noexcept { _margin = margin; }

		// queries
		bool RayCast( const v3df& from, const v3df& direction, float maxDistance, RayHit& hit, int excludeBody = -1, uint32_t mask = 0xffffffff ) const;
		void QueryAABB( const AABB& box, const std::function<bool( int bodyId, int shapeIndex )>& callback ) const;

		// debug / stats
		void GetDebugContacts( std::vector<DebugContact>& out ) const;
		int GetPairCount() const { return (int)_pairs.size(); }
		int GetIslandCount() const noexcept { return _islandCount; }
		int GetAwakeBodyCount() const;

	private:
		struct ProxyData
		{
			int body;
			int shape;
		};

		void UpdateBroadphase( float dt );
		void UpdateShapeAABBs( WorldBody& wb, float dt );
		void CreatePairIfNeeded( int proxyA, int proxyB );
		void DestroyPair( BodyPair* pair );
		void BuildIslands();
		static uint64_t PairKey( int proxyA, int proxyB );

		std::vector<WorldBody*> _bodies;        // index = body id, nullptr = removed
		std::vector<ProxyData> _proxyData;      // index = broadphase proxy id
		BroadPhaseBVH _broadphase;
		std::unordered_map<uint64_t, BodyPair*> _pairs;
		std::vector<std::vector<WorldBody*>> _islands;
		std::vector<std::vector<BodyPair*>> _islandPairs;
		int _islandCount;

		std::vector<std::pair<int, std::function<void( float )>>> _listeners;
		int _nextListenerId;

		SolverSettings _settings;
		v3df _gravity;
		float _defaultLinearDamp;
		float _defaultAngularDamp;
		float _margin;
		float _fixedDt;
		float _accumulator;
		int _maxSteps;
	};
}

#endif
