#include "BroadPhaseBVH.h"

namespace Physics
{

BroadPhaseBVH::BroadPhaseBVH() : _root( NullNode ), _freeList( NullNode )
{
}

int BroadPhaseBVH::AllocateNode()
{
	if ( _freeList == NullNode )
	{
		_nodes.push_back( Node() );
		_nodes.back().height = 0;
		return (int)_nodes.size() - 1;
	}
	int node = _freeList;
	_freeList = _nodes[node].parent;
	_nodes[node] = Node();
	_nodes[node].height = 0;
	return node;
}

void BroadPhaseBVH::FreeNode( int node )
{
	_nodes[node].parent = _freeList;
	_nodes[node].height = -1;
	_freeList = node;
}

int BroadPhaseBVH::CreateProxy( const AABB& aabb, void* userData, float margin )
{
	int proxy = AllocateNode();
	_nodes[proxy].aabb = aabb.Grown( margin );
	_nodes[proxy].userData = userData;
	InsertLeaf( proxy );
	return proxy;
}

void BroadPhaseBVH::DestroyProxy( int proxy )
{
	RemoveLeaf( proxy );
	FreeNode( proxy );
}

bool BroadPhaseBVH::MoveProxy( int proxy, const AABB& aabb, float margin )
{
	if ( _nodes[proxy].aabb.Contains( aabb ) )
		return false;

	RemoveLeaf( proxy );
	_nodes[proxy].aabb = aabb.Grown( margin );
	InsertLeaf( proxy );
	return true;
}

// Sibling chosen by the surface-area heuristic (Box2D's b2DynamicTree).
void BroadPhaseBVH::InsertLeaf( int leaf )
{
	if ( _root == NullNode )
	{
		_root = leaf;
		_nodes[leaf].parent = NullNode;
		return;
	}

	AABB leafBox = _nodes[leaf].aabb;
	int index = _root;
	while ( !_nodes[index].IsLeaf() )
	{
		int c1 = _nodes[index].child1, c2 = _nodes[index].child2;
		float area = _nodes[index].aabb.SurfaceArea();
		float combined = _nodes[index].aabb.Merged( leafBox ).SurfaceArea();
		float cost = 2.0f * combined;
		float inheritance = 2.0f * ( combined - area );

		float cost1 = leafBox.Merged( _nodes[c1].aabb ).SurfaceArea() + inheritance;
		if ( !_nodes[c1].IsLeaf() ) cost1 -= _nodes[c1].aabb.SurfaceArea();
		float cost2 = leafBox.Merged( _nodes[c2].aabb ).SurfaceArea() + inheritance;
		if ( !_nodes[c2].IsLeaf() ) cost2 -= _nodes[c2].aabb.SurfaceArea();

		if ( cost < cost1 && cost < cost2 ) break;
		index = cost1 < cost2 ? c1 : c2;
	}

	int sibling = index;
	int oldParent = _nodes[sibling].parent;
	int newParent = AllocateNode();
	_nodes[newParent].parent = oldParent;
	_nodes[newParent].aabb = leafBox.Merged( _nodes[sibling].aabb );
	_nodes[newParent].height = _nodes[sibling].height + 1;
	_nodes[newParent].child1 = sibling;
	_nodes[newParent].child2 = leaf;
	_nodes[sibling].parent = newParent;
	_nodes[leaf].parent = newParent;

	if ( oldParent != NullNode )
	{
		if ( _nodes[oldParent].child1 == sibling ) _nodes[oldParent].child1 = newParent;
		else _nodes[oldParent].child2 = newParent;
	}
	else
	{
		_root = newParent;
	}

	// Refit and rebalance up to the root.
	index = _nodes[leaf].parent;
	while ( index != NullNode )
	{
		index = Balance( index );
		int c1 = _nodes[index].child1, c2 = _nodes[index].child2;
		_nodes[index].height = 1 + ( std::max )( _nodes[c1].height, _nodes[c2].height );
		_nodes[index].aabb = _nodes[c1].aabb.Merged( _nodes[c2].aabb );
		index = _nodes[index].parent;
	}
}

void BroadPhaseBVH::RemoveLeaf( int leaf )
{
	if ( leaf == _root )
	{
		_root = NullNode;
		return;
	}

	int parent = _nodes[leaf].parent;
	int grandParent = _nodes[parent].parent;
	int sibling = _nodes[parent].child1 == leaf ? _nodes[parent].child2 : _nodes[parent].child1;

	if ( grandParent != NullNode )
	{
		if ( _nodes[grandParent].child1 == parent ) _nodes[grandParent].child1 = sibling;
		else _nodes[grandParent].child2 = sibling;
		_nodes[sibling].parent = grandParent;
		FreeNode( parent );

		int index = grandParent;
		while ( index != NullNode )
		{
			index = Balance( index );
			int c1 = _nodes[index].child1, c2 = _nodes[index].child2;
			_nodes[index].aabb = _nodes[c1].aabb.Merged( _nodes[c2].aabb );
			_nodes[index].height = 1 + ( std::max )( _nodes[c1].height, _nodes[c2].height );
			index = _nodes[index].parent;
		}
	}
	else
	{
		_root = sibling;
		_nodes[sibling].parent = NullNode;
		FreeNode( parent );
	}
}

// AVL-style rotation when one side is more than one level taller.
int BroadPhaseBVH::Balance( int iA )
{
	Node& A = _nodes[iA];
	if ( A.IsLeaf() || A.height < 2 ) return iA;

	int iB = A.child1, iC = A.child2;
	int balance = _nodes[iC].height - _nodes[iB].height;

	auto rotate = [&]( int iUp, int iOther, bool upIsChild2 ) -> int
	{
		// iUp is promoted above iA; iOther stays under iA.
		Node& up = _nodes[iUp];
		int iF = up.child1, iG = up.child2;

		up.child1 = iA;
		up.parent = _nodes[iA].parent;
		_nodes[iA].parent = iUp;

		if ( up.parent != NullNode )
		{
			if ( _nodes[up.parent].child1 == iA ) _nodes[up.parent].child1 = iUp;
			else _nodes[up.parent].child2 = iUp;
		}
		else
		{
			_root = iUp;
		}

		int keep = _nodes[iF].height > _nodes[iG].height ? iF : iG;
		int give = keep == iF ? iG : iF;
		up.child2 = keep;
		if ( upIsChild2 ) _nodes[iA].child2 = give; else _nodes[iA].child1 = give;
		_nodes[give].parent = iA;

		_nodes[iA].aabb = _nodes[iOther].aabb.Merged( _nodes[give].aabb );
		up.aabb = _nodes[iA].aabb.Merged( _nodes[keep].aabb );
		_nodes[iA].height = 1 + ( std::max )( _nodes[iOther].height, _nodes[give].height );
		up.height = 1 + ( std::max )( _nodes[iA].height, _nodes[keep].height );
		return iUp;
	};

	if ( balance > 1 ) return rotate( iC, iB, true );
	if ( balance < -1 ) return rotate( iB, iC, false );
	return iA;
}

void BroadPhaseBVH::Query( const AABB& aabb, const std::function<bool( int )>& callback ) const
{
	if ( _root == NullNode ) return;
	int stack[256];
	int count = 0;
	stack[count++] = _root;
	while ( count > 0 )
	{
		int node = stack[--count];
		if ( !_nodes[node].aabb.Intersects( aabb ) ) continue;
		if ( _nodes[node].IsLeaf() )
		{
			if ( !callback( node ) ) return;
		}
		else if ( count < 254 )
		{
			stack[count++] = _nodes[node].child1;
			stack[count++] = _nodes[node].child2;
		}
	}
}

void BroadPhaseBVH::RayQuery( const v3df& from, const v3df& direction, float maxDistance, const std::function<bool( int )>& callback ) const
{
	if ( _root == NullNode ) return;

	auto hits = [&]( const AABB& box ) -> bool
	{
		float tMin = 0.0f, tMax = maxDistance;
		for ( int a = 0; a < 3; a++ )
		{
			float d = direction[a], o = from[a];
			if ( fabsf( d ) < 1e-9f )
			{
				if ( o < box.minimum[a] || o > box.maximum[a] ) return false;
				continue;
			}
			float t1 = ( box.minimum[a] - o ) / d, t2 = ( box.maximum[a] - o ) / d;
			if ( t1 > t2 ) std::swap( t1, t2 );
			tMin = ( std::max )( tMin, t1 );
			tMax = ( std::min )( tMax, t2 );
			if ( tMin > tMax ) return false;
		}
		return true;
	};

	int stack[256];
	int count = 0;
	stack[count++] = _root;
	while ( count > 0 )
	{
		int node = stack[--count];
		if ( !hits( _nodes[node].aabb ) ) continue;
		if ( _nodes[node].IsLeaf() )
		{
			if ( !callback( node ) ) return;
		}
		else if ( count < 254 )
		{
			stack[count++] = _nodes[node].child1;
			stack[count++] = _nodes[node].child2;
		}
	}
}

}
