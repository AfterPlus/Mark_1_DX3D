#include "NarrowPhase.h"

namespace Physics
{

#pragma region Helpers
// Closest points between segments p1-q1 and p2-q2 (Ericson 5.1.9).
static void ClosestPointsSegments( const v3df& p1, const v3df& q1, const v3df& p2, const v3df& q2, v3df& c1, v3df& c2 )
{
	v3df d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
	float a = d1.dot( d1 ), e = d2.dot( d2 ), f = d2.dot( r );
	float s, t;

	if ( a <= 1e-9f && e <= 1e-9f ) { c1 = p1; c2 = p2; return; }
	if ( a <= 1e-9f ) { s = 0.0f; t = Clampf( f / e, 0.0f, 1.0f ); }
	else
	{
		float c = d1.dot( r );
		if ( e <= 1e-9f ) { t = 0.0f; s = Clampf( -c / a, 0.0f, 1.0f ); }
		else
		{
			float b = d1.dot( d2 );
			float denom = a * e - b * b;
			s = denom != 0.0f ? Clampf( ( b * f - c * e ) / denom, 0.0f, 1.0f ) : 0.0f;
			t = ( b * s + f ) / e;
			if ( t < 0.0f ) { t = 0.0f; s = Clampf( -c / a, 0.0f, 1.0f ); }
			else if ( t > 1.0f ) { t = 1.0f; s = Clampf( ( b - c ) / a, 0.0f, 1.0f ); }
		}
	}
	c1 = p1 + d1 * s;
	c2 = p2 + d2 * t;
}

struct OrientedBox
{
	v3df center;
	v3df axis[3];
	float half[3];

	OrientedBox( const BoxShape& box, const Xform& xf )
	{
		center = xf.origin;
		for ( int i = 0; i < 3; i++ ) axis[i] = xf.basis.Column( i );
		half[0] = box.halfExtents.x; half[1] = box.halfExtents.y; half[2] = box.halfExtents.z;
	}

	float Project( const v3df& l ) const
	{
		return half[0] * fabsf( axis[0].dot( l ) ) + half[1] * fabsf( axis[1].dot( l ) ) + half[2] * fabsf( axis[2].dot( l ) );
	}
};

// Keeps the part of the polygon with dot(normal, p) <= offset.
static int ClipPolygon( const v3df* in, int count, const v3df& normal, float offset, v3df* out )
{
	int n = 0;
	for ( int i = 0; i < count; i++ )
	{
		const v3df& p = in[i];
		const v3df& q = in[( i + 1 ) % count];
		float dp = normal.dot( p ) - offset;
		float dq = normal.dot( q ) - offset;
		if ( dp <= 0.0f ) out[n++] = p;
		if ( ( dp < 0.0f && dq > 0.0f ) || ( dp > 0.0f && dq < 0.0f ) )
			out[n++] = p + ( q - p ) * ( dp / ( dp - dq ) );
	}
	return n;
}

// Face contact: `ref` face `refAxis` (outward normal `n`, pointing at `inc`) against the incident face of `inc`.
// Calls back (point on the reference face, point on the incident box).
static void ClipFaceContact( const OrientedBox& ref, int refAxis, const v3df& n, const OrientedBox& inc,
							 const std::function<void( const v3df&, const v3df& )>& emit )
{
	// Incident face: the face of `inc` most opposite to n.
	int k = 0;
	float best = -1.0f;
	for ( int i = 0; i < 3; i++ )
	{
		float d = fabsf( inc.axis[i].dot( n ) );
		if ( d > best ) { best = d; k = i; }
	}
	v3df outward = inc.axis[k] * ( inc.axis[k].dot( n ) > 0.0f ? -1.0f : 1.0f );
	v3df faceCenter = inc.center + outward * inc.half[k];
	int u = ( k + 1 ) % 3, v = ( k + 2 ) % 3;
	v3df du = inc.axis[u] * inc.half[u], dv = inc.axis[v] * inc.half[v];

	v3df polyA[16], polyB[16];
	polyA[0] = faceCenter + du + dv;
	polyA[1] = faceCenter - du + dv;
	polyA[2] = faceCenter - du - dv;
	polyA[3] = faceCenter + du - dv;
	int count = 4;

	// Clip against the four side planes of the reference face.
	for ( int s = 1; s <= 2 && count > 0; s++ )
	{
		int j = ( refAxis + s ) % 3;
		v3df axis = ref.axis[j];
		float c = axis.dot( ref.center );
		count = ClipPolygon( polyA, count, axis, c + ref.half[j], polyB );
		count = ClipPolygon( polyB, count, axis * -1.0f, -c + ref.half[j], polyA );
	}

	float faceOffset = n.dot( ref.center ) + ref.half[refAxis];
	for ( int i = 0; i < count; i++ )
	{
		float separation = n.dot( polyA[i] ) - faceOffset;
		if ( separation <= 0.0f )
			emit( polyA[i] - n * separation, polyA[i] );
	}
}
#pragma endregion

#pragma region Convex
static void SphereSphere( const SphereShape& a, const Xform& xa, const SphereShape& b, const Xform& xb, const ContactCallback& cb )
{
	v3df d = xb.origin - xa.origin;
	float dist = d.magnitude();
	if ( dist >= a.radius + b.radius ) return;
	v3df n = dist > 1e-6f ? d * ( 1.0f / dist ) : v3df( 0.0f, 1.0f, 0.0f );
	cb( xa.origin + n * a.radius, xb.origin - n * b.radius, n );
}

// A = box, B = sphere
static void BoxSphere( const BoxShape& a, const Xform& xa, const SphereShape& b, const Xform& xb, const ContactCallback& cb )
{
	v3df c = xa.XfInv( xb.origin );
	v3df h = a.halfExtents;
	v3df q( Clampf( c.x, -h.x, h.x ), Clampf( c.y, -h.y, h.y ), Clampf( c.z, -h.z, h.z ) );
	v3df d = c - q;
	float dist2 = d.squareMagnitude();

	if ( dist2 > 1e-12f )
	{
		if ( dist2 >= b.radius * b.radius ) return;
		float dist = sqrtf( dist2 );
		v3df nLocal = d * ( 1.0f / dist );
		v3df n = xa.basis.Xform( nLocal );
		cb( xa.Xf( q ), xb.origin - n * b.radius, n );
		return;
	}

	// Centre inside the box: push out through the nearest face.
	int axis = 0;
	float best = h.x - fabsf( c.x );
	for ( int i = 1; i < 3; i++ )
	{
		float depth = h[i] - fabsf( c[i] );
		if ( depth < best ) { best = depth; axis = i; }
	}
	v3df nLocal( 0.0f, 0.0f, 0.0f );
	nLocal[axis] = c[axis] < 0.0f ? -1.0f : 1.0f;
	v3df onFace = c;
	onFace[axis] = nLocal[axis] * h[axis];
	v3df n = xa.basis.Xform( nLocal );
	cb( xa.Xf( onFace ), xb.origin - n * b.radius, n );
}

static void BoxBox( const BoxShape& a, const Xform& xa, const BoxShape& b, const Xform& xb, const ContactCallback& cb )
{
	OrientedBox A( a, xa ), B( b, xb );
	v3df t = B.center - A.center;

	float facePenA = FLT_MAX, facePenB = FLT_MAX, edgePen = FLT_MAX;
	int faceA = -1, faceB = -1, edgeI = -1, edgeJ = -1;
	v3df edgeAxis;

	for ( int i = 0; i < 3; i++ )
	{
		float pen = A.half[i] + B.Project( A.axis[i] ) - fabsf( t.dot( A.axis[i] ) );
		if ( pen < 0.0f ) return;
		if ( pen < facePenA ) { facePenA = pen; faceA = i; }
	}
	for ( int i = 0; i < 3; i++ )
	{
		float pen = A.Project( B.axis[i] ) + B.half[i] - fabsf( t.dot( B.axis[i] ) );
		if ( pen < 0.0f ) return;
		if ( pen < facePenB ) { facePenB = pen; faceB = i; }
	}
	for ( int i = 0; i < 3; i++ )
	{
		for ( int j = 0; j < 3; j++ )
		{
			v3df l = A.axis[i].cross( B.axis[j] );
			float len = l.magnitude();
			if ( len < 1e-4f ) continue;     // parallel edges: covered by the face axes
			l = l * ( 1.0f / len );
			float pen = A.Project( l ) + B.Project( l ) - fabsf( t.dot( l ) );
			if ( pen < 0.0f ) return;
			if ( pen < edgePen ) { edgePen = pen; edgeI = i; edgeJ = j; edgeAxis = l; }
		}
	}

	// Prefer faces (stable, several points), and A's face over B's, unless the other is clearly better.
	const float relTol = 0.95f, absTol = 0.005f;
	bool useB = facePenB < relTol * facePenA - absTol;
	float facePen = useB ? facePenB : facePenA;

	if ( edgeI >= 0 && edgePen < relTol * facePen - absTol )
	{
		v3df n = edgeAxis;
		if ( n.dot( t ) < 0.0f ) n = n * -1.0f;

		// The edge of A furthest along n, the edge of B furthest along -n.
		v3df pa = A.center, pb = B.center;
		for ( int k = 0; k < 3; k++ )
		{
			if ( k != edgeI ) pa = pa + A.axis[k] * ( A.half[k] * ( A.axis[k].dot( n ) > 0.0f ? 1.0f : -1.0f ) );
			if ( k != edgeJ ) pb = pb + B.axis[k] * ( B.half[k] * ( B.axis[k].dot( n ) > 0.0f ? -1.0f : 1.0f ) );
		}
		v3df ea = A.axis[edgeI] * A.half[edgeI], eb = B.axis[edgeJ] * B.half[edgeJ];
		v3df ca, cbp;
		ClosestPointsSegments( pa - ea, pa + ea, pb - eb, pb + eb, ca, cbp );
		cb( ca, cbp, n );
		return;
	}

	if ( !useB )
	{
		v3df n = A.axis[faceA];
		if ( n.dot( t ) < 0.0f ) n = n * -1.0f;
		ClipFaceContact( A, faceA, n, B, [&]( const v3df& onRef, const v3df& onInc ) { cb( onRef, onInc, n ); } );
	}
	else
	{
		v3df n = B.axis[faceB];
		if ( n.dot( t ) < 0.0f ) n = n * -1.0f;          // A -> B
		v3df nRef = n * -1.0f;                            // B -> A
		ClipFaceContact( B, faceB, nRef, A, [&]( const v3df& onRef, const v3df& onInc ) { cb( onInc, onRef, n ); } );
	}
}
#pragma endregion

#pragma region Plane
// A = convex, B = plane
static void SpherePlane( const SphereShape& a, const Xform& xa, const PlaneShape& b, const Xform& xb, const ContactCallback& cb )
{
	v3df normal = xb.basis.Xform( b.normal );
	float offset = normal.dot( xb.origin ) + b.offset;
	float dist = normal.dot( xa.origin ) - offset;
	if ( dist > a.radius ) return;
	cb( xa.origin - normal * a.radius, xa.origin - normal * dist, normal * -1.0f );
}

static void BoxPlane( const BoxShape& a, const Xform& xa, const PlaneShape& b, const Xform& xb, const ContactCallback& cb )
{
	v3df normal = xb.basis.Xform( b.normal );
	float offset = normal.dot( xb.origin ) + b.offset;
	v3df h = a.halfExtents;

	// Quick reject: the box's lowest point along the normal.
	OrientedBox box( a, xa );
	if ( normal.dot( box.center ) - box.Project( normal ) > offset ) return;

	for ( int i = 0; i < 8; i++ )
	{
		v3df corner = xa.Xf( v3df( ( i & 1 ) ? h.x : -h.x, ( i & 2 ) ? h.y : -h.y, ( i & 4 ) ? h.z : -h.z ) );
		float dist = normal.dot( corner ) - offset;
		if ( dist <= 0.0f )
			cb( corner, corner - normal * dist, normal * -1.0f );
	}
}
#pragma endregion

#pragma region HeightField
// A = sphere, B = height field
static void SphereHeightField( const SphereShape& a, const Xform& xa, const HeightFieldShape& b, const Xform& xb, const ContactCallback& cb )
{
	v3df c = xb.XfInv( xa.origin );
	float r = a.radius;
	AABB box( c - v3df( r, r, r ), c + v3df( r, r, r ) );

	b.CullTriangles( box, [&]( const v3df& p0, const v3df& p1, const v3df& p2 )
	{
		v3df triNormal = ( p1 - p0 ).cross( p2 - p0 ).normalize();
		v3df q = ClosestPointOnTriangle( c, p0, p1, p2 );
		v3df d = c - q;
		float dist = d.magnitude();
		if ( dist >= r ) return;

		v3df nLocal;
		float side = d.dot( triNormal );
		if ( dist > 1e-6f && side > 0.0f )
		{
			nLocal = d * ( -1.0f / dist );
		}
		else
		{
			// Centre at or under the surface: only this triangle's own face may push it out.
			if ( ( d - triNormal * side ).magnitude() > 1e-3f ) return;
			nLocal = triNormal * -1.0f;
		}
		v3df n = xb.basis.Xform( nLocal );
		cb( xb.Xf( c + nLocal * r ), xb.Xf( q ), n );
	} );
}

// A = box, B = height field. Corners under the surface, plus surface vertices poking into the box.
static void BoxHeightField( const BoxShape& a, const Xform& xa, const HeightFieldShape& b, const Xform& xb, const ContactCallback& cb )
{
	Xform rel;    // box -> height field local
	rel.basis = xb.basis.Transposed() * xa.basis;
	rel.origin = xb.XfInv( xa.origin );
	v3df h = a.halfExtents;

	for ( int i = 0; i < 8; i++ )
	{
		v3df corner = rel.Xf( v3df( ( i & 1 ) ? h.x : -h.x, ( i & 2 ) ? h.y : -h.y, ( i & 4 ) ? h.z : -h.z ) );
		float height;
		v3df normal;
		if ( !b.GetHeightAndNormal( corner.x, corner.z, height, normal ) ) continue;
		float dist = ( corner.y - height ) * normal.y;
		if ( dist > 0.0f ) continue;
		v3df n = xb.basis.Xform( normal * -1.0f );
		cb( xb.Xf( corner ), xb.Xf( corner - normal * dist ), n );
	}

	AABB local = a.GetAABB( rel );
	float ox = ( b.GetWidth() - 1 ) * 0.5f, oz = ( b.GetDepth() - 1 ) * 0.5f;
	int x0 = ( std::max )( 0, (int)ceilf( local.minimum.x / b.GetCellSize() + ox ) );
	int x1 = ( std::min )( b.GetWidth() - 1, (int)floorf( local.maximum.x / b.GetCellSize() + ox ) );
	int z0 = ( std::max )( 0, (int)ceilf( local.minimum.z / b.GetCellSize() + oz ) );
	int z1 = ( std::min )( b.GetDepth() - 1, (int)floorf( local.maximum.z / b.GetCellSize() + oz ) );

	for ( int z = z0; z <= z1; z++ )
	{
		for ( int x = x0; x <= x1; x++ )
		{
			v3df vertex = b.GetVertex( x, z );
			v3df q = rel.XfInv( vertex );       // in box space
			int axis = -1;
			float best = FLT_MAX;
			for ( int k = 0; k < 3; k++ )
			{
				float depth = h[k] - fabsf( q[k] );
				if ( depth < 0.0f ) { axis = -1; best = -1.0f; break; }
				if ( depth < best ) { best = depth; axis = k; }
			}
			if ( axis < 0 ) continue;
			v3df nBox( 0.0f, 0.0f, 0.0f );
			nBox[axis] = q[axis] < 0.0f ? -1.0f : 1.0f;    // out of the box through the nearest face, toward the ground
			v3df onFace = q;
			onFace[axis] = nBox[axis] * h[axis];
			cb( xa.Xf( onFace ), xb.Xf( vertex ), xa.basis.Xform( nBox ) );
		}
	}
}
#pragma endregion

static bool CollideOrdered( const Shape& a, const Xform& xa, const Shape& b, const Xform& xb, const ContactCallback& cb )
{
	ShapeType ta = a.GetType(), tb = b.GetType();

	if ( ta == ShapeType::Sphere && tb == ShapeType::Sphere ) { SphereSphere( (const SphereShape&)a, xa, (const SphereShape&)b, xb, cb ); return true; }
	if ( ta == ShapeType::Box && tb == ShapeType::Sphere ) { BoxSphere( (const BoxShape&)a, xa, (const SphereShape&)b, xb, cb ); return true; }
	if ( ta == ShapeType::Box && tb == ShapeType::Box ) { BoxBox( (const BoxShape&)a, xa, (const BoxShape&)b, xb, cb ); return true; }
	if ( ta == ShapeType::Sphere && tb == ShapeType::Plane ) { SpherePlane( (const SphereShape&)a, xa, (const PlaneShape&)b, xb, cb ); return true; }
	if ( ta == ShapeType::Box && tb == ShapeType::Plane ) { BoxPlane( (const BoxShape&)a, xa, (const PlaneShape&)b, xb, cb ); return true; }
	if ( ta == ShapeType::Sphere && tb == ShapeType::HeightField ) { SphereHeightField( (const SphereShape&)a, xa, (const HeightFieldShape&)b, xb, cb ); return true; }
	if ( ta == ShapeType::Box && tb == ShapeType::HeightField ) { BoxHeightField( (const BoxShape&)a, xa, (const HeightFieldShape&)b, xb, cb ); return true; }
	return false;
}

bool CollideShapes( const Shape& a, const Xform& xa, const Shape& b, const Xform& xb, const ContactCallback& callback )
{
	if ( CollideOrdered( a, xa, b, xb, callback ) )
		return true;

	// Same test with the roles swapped; swap the points back and flip the normal.
	return CollideOrdered( b, xb, a, xa, [&]( const v3df& pointB, const v3df& pointA, const v3df& normal )
	{
		callback( pointA, pointB, normal * -1.0f );
	} );
}

}
