#pragma once
#ifndef PHYSICS_BROADPHASEBVH_H
#define PHYSICS_BROADPHASEBVH_H

#include "Shapes.h"

namespace Physics
{
	// Godot's GodotBroadPhase3DBVH (A5): a dynamic tree of fattened AABBs. A proxy only moves in the tree when its tight
	// box leaves its fat box, so most steps touch nothing. Pairs are found by querying the tree with each moved proxy.
	class BroadPhaseBVH
	{
	public:
		static const int NullNode = -1;

		BroadPhaseBVH();

		// Returns the proxy id. `margin` fattens the stored box.
		int CreateProxy( const AABB& aabb, void* userData, float margin );
		void DestroyProxy( int proxy );
		// True if the proxy had to be re-inserted (its box left the fat box).
		bool MoveProxy( int proxy, const AABB& aabb, float margin );

		const AABB& GetFatAABB( int proxy ) const { return _nodes[proxy].aabb; }
		void* GetUserData( int proxy ) const { return _nodes[proxy].userData; }

		// Every proxy whose fat box overlaps `aabb`. The callback returns false to stop.
		void Query( const AABB& aabb, const std::function<bool( int proxy )>& callback ) const;
		// Every proxy whose fat box the segment from -> from + direction * maxDistance may cross.
		void RayQuery( const v3df& from, const v3df& direction, float maxDistance, const std::function<bool( int proxy )>& callback ) const;

	private:
		struct Node
		{
			AABB aabb;
			void* userData = nullptr;
			int parent = NullNode;
			int child1 = NullNode;
			int child2 = NullNode;
			int height = -1;        // -1 = free
			bool IsLeaf() const { return child1 == NullNode; }
		};

		int AllocateNode();
		void FreeNode( int node );
		void InsertLeaf( int leaf );
		void RemoveLeaf( int leaf );
		int Balance( int node );

		std::vector<Node> _nodes;
		int _root;
		int _freeList;
	};
}

#endif
