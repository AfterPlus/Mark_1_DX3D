#pragma once
#ifndef PHYSICS_NARROWPHASE_H
#define PHYSICS_NARROWPHASE_H

#include "Shapes.h"

namespace Physics
{
	// Receives one contact: the deepest point of A inside B, the matching point on B's surface, and the normal pointing
	// from A toward B. Penetration depth = dot(pointA - pointB, normal) > 0.
	typedef std::function<void( const v3df& pointA, const v3df& pointB, const v3df& normal )> ContactCallback;

	// Godot's GodotCollisionSolver3D::solve_static (A5): dispatches on the two shape types.
	//   convex vs convex: SAT (box-box clips the incident face against the reference face, so a resting box gets up to
	//                     4 points in one go), analytic sphere routines;
	//   convex vs plane:  support points against the plane;
	//   convex vs height field: the grid is culled to the convex shape's box, then each triangle (sphere) or each
	//                     corner over the surface (box) is tested.
	// The transforms should be relative to body A's origin (the caller subtracts it) to keep precision far from the
	// world origin; the points come back in that same frame.
	// Returns false if the pair of types is not supported (e.g. two infinite planes).
	bool CollideShapes( const Shape& a, const Xform& xa, const Shape& b, const Xform& xb, const ContactCallback& callback );
}

#endif
