#pragma once
#ifndef PHYSICS_SHAPES_H
#define PHYSICS_SHAPES_H

#include "../PhysicsCommon.h"
#include "../Math/Basis.h"

namespace Physics
{
	struct AABB
	{
		v3df minimum;
		v3df maximum;

		AABB() {}
		AABB( const v3df& lo, const v3df& hi ) : minimum( lo ), maximum( hi ) {}

		bool Intersects( const AABB& o ) const
		{
			return minimum.x <= o.maximum.x && maximum.x >= o.minimum.x &&
				   minimum.y <= o.maximum.y && maximum.y >= o.minimum.y &&
				   minimum.z <= o.maximum.z && maximum.z >= o.minimum.z;
		}
		bool Contains( const AABB& o ) const
		{
			return minimum.x <= o.minimum.x && minimum.y <= o.minimum.y && minimum.z <= o.minimum.z &&
				   maximum.x >= o.maximum.x && maximum.y >= o.maximum.y && maximum.z >= o.maximum.z;
		}
		AABB Merged( const AABB& o ) const
		{
			return AABB( v3df( ( std::min )( minimum.x, o.minimum.x ), ( std::min )( minimum.y, o.minimum.y ), ( std::min )( minimum.z, o.minimum.z ) ),
						 v3df( ( std::max )( maximum.x, o.maximum.x ), ( std::max )( maximum.y, o.maximum.y ), ( std::max )( maximum.z, o.maximum.z ) ) );
		}
		AABB Grown( float margin ) const
		{
			return AABB( minimum - v3df( margin, margin, margin ), maximum + v3df( margin, margin, margin ) );
		}
		// Expands toward a motion (Godot expands a CCD body's AABB along its velocity).
		AABB Expanded( const v3df& motion ) const
		{
			AABB r = *this;
			if ( motion.x < 0 ) r.minimum.x += motion.x; else r.maximum.x += motion.x;
			if ( motion.y < 0 ) r.minimum.y += motion.y; else r.maximum.y += motion.y;
			if ( motion.z < 0 ) r.minimum.z += motion.z; else r.maximum.z += motion.z;
			return r;
		}
		float SurfaceArea() const
		{
			v3df d = maximum - minimum;
			return 2.0f * ( d.x * d.y + d.y * d.z + d.z * d.x );
		}
		v3df Center() const { return ( minimum + maximum ) * 0.5f; }
		v3df HalfSize() const { return ( maximum - minimum ) * 0.5f; }

		// The box of `local` after a rigid transform.
		static AABB Transformed( const AABB& local, const Xform& xf );
	};

	enum class ShapeType
	{
		Sphere,
		Box,
		Plane,          // Godot's WorldBoundaryShape3D: an infinite plane, solid on the side opposite its normal
		HeightField     // Godot's HeightMapShape3D: a regular grid of heights, centred on its origin
	};

	// Everything is in the shape's local space; the owner places it with an Xform.
	class Shape
	{
	public:
		explicit Shape( ShapeType type ) : _type( type ) {}
		virtual ~Shape() = default;

		ShapeType GetType() const noexcept { return _type; }
		// Infinite or concave shapes can only belong to static (or kinematic) bodies.
		bool IsConcaveOrInfinite() const noexcept { return _type == ShapeType::Plane || _type == ShapeType::HeightField; }

		virtual AABB GetLocalAABB() const = 0;
		AABB GetAABB( const Xform& xf ) const { return AABB::Transformed( GetLocalAABB(), xf ); }

		// A3: mass is spread over a body's shapes in proportion to this ("area" in the Godot code).
		virtual float GetVolume() const = 0;
		// Principal moments of inertia for `mass` (local axes).
		virtual v3df GetMomentOfInertia( float mass ) const = 0;
		// Points of the shape furthest along `direction` (local). Returns how many (<= maxCount). Used by CCD.
		virtual int GetSupports( const v3df& direction, v3df* out, int maxCount ) const { (void)direction; (void)out; (void)maxCount; return 0; }
		// Ray in local space; `direction` is unit length. On a hit returns the distance and the surface normal.
		virtual bool IntersectRay( const v3df& from, const v3df& direction, float maxDistance, float& distance, v3df& normal ) const = 0;

	private:
		ShapeType _type;
	};

	class SphereShape : public Shape
	{
	public:
		explicit SphereShape( float radius ) : Shape( ShapeType::Sphere ), radius( radius ) {}
		AABB GetLocalAABB() const override { return AABB( v3df( -radius, -radius, -radius ), v3df( radius, radius, radius ) ); }
		float GetVolume() const override { return 4.0f / 3.0f * 3.14159265f * radius * radius * radius; }
		v3df GetMomentOfInertia( float mass ) const override { float i = 0.4f * mass * radius * radius; return v3df( i, i, i ); }
		int GetSupports( const v3df& direction, v3df* out, int maxCount ) const override;
		bool IntersectRay( const v3df& from, const v3df& direction, float maxDistance, float& distance, v3df& normal ) const override;

		float radius;
	};

	class BoxShape : public Shape
	{
	public:
		explicit BoxShape( const v3df& halfExtents ) : Shape( ShapeType::Box ), halfExtents( halfExtents ) {}
		AABB GetLocalAABB() const override { return AABB( halfExtents * -1.0f, halfExtents ); }
		float GetVolume() const override { return 8.0f * halfExtents.x * halfExtents.y * halfExtents.z; }
		v3df GetMomentOfInertia( float mass ) const override;
		int GetSupports( const v3df& direction, v3df* out, int maxCount ) const override;
		bool IntersectRay( const v3df& from, const v3df& direction, float maxDistance, float& distance, v3df& normal ) const override;

		v3df halfExtents;
	};

	// Points p with dot(normal, p) <= offset are inside.
	class PlaneShape : public Shape
	{
	public:
		PlaneShape( const v3df& normal, float offset ) : Shape( ShapeType::Plane ), normal( normal.normalize() ), offset( offset ) {}
		AABB GetLocalAABB() const override { const float big = 1e6f; return AABB( v3df( -big, -big, -big ), v3df( big, big, big ) ); }
		float GetVolume() const override { return 0.0f; }
		v3df GetMomentOfInertia( float ) const override { return v3df( 0.0f, 0.0f, 0.0f ); }
		bool IntersectRay( const v3df& from, const v3df& direction, float maxDistance, float& distance, v3df& normal ) const override;

		v3df normal;
		float offset;
	};

	// width x depth height samples, `cellSize` metres apart, centred on the origin (x along width, z along depth).
	// Ground tip from the reference: a grid lookup finds the triangles under a body in O(1).
	class HeightFieldShape : public Shape
	{
	public:
		HeightFieldShape( int width, int depth, float cellSize, const std::vector<float>& heights );

		AABB GetLocalAABB() const override { return _aabb; }
		float GetVolume() const override { return 0.0f; }
		v3df GetMomentOfInertia( float ) const override { return v3df( 0.0f, 0.0f, 0.0f ); }
		bool IntersectRay( const v3df& from, const v3df& direction, float maxDistance, float& distance, v3df& normal ) const override;

		// Height and up-facing surface normal of the triangle under local (x, z). False outside the grid.
		bool GetHeightAndNormal( float x, float z, float& height, v3df& normal ) const;
		void SetHeight( int x, int z, float height );
		float GetSample( int x, int z ) const { return _heights[(size_t)z * _width + x]; }
		int GetWidth() const noexcept { return _width; }
		int GetDepth() const noexcept { return _depth; }
		float GetCellSize() const noexcept { return _cellSize; }
		v3df GetVertex( int x, int z ) const;

		// The (up to two) triangles of every cell overlapping the local box [minimum, maximum] in x/z.
		void CullTriangles( const AABB& localBox, const std::function<void( const v3df& a, const v3df& b, const v3df& c )>& callback ) const;

	private:
		void RecomputeBounds();
		bool RayCell( int cx, int cz, const v3df& from, const v3df& direction, float maxDistance, float& distance, v3df& normal ) const;

		int _width;
		int _depth;
		float _cellSize;
		std::vector<float> _heights;
		AABB _aabb;
	};

	// Closest point to p on triangle abc.
	v3df ClosestPointOnTriangle( const v3df& p, const v3df& a, const v3df& b, const v3df& c );
	// Ray / triangle (Moller-Trumbore), both sides.
	bool RayTriangle( const v3df& from, const v3df& direction, const v3df& a, const v3df& b, const v3df& c, float& t );
}

#endif
