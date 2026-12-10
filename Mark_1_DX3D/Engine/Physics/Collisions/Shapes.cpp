#include "Shapes.h"

namespace Physics
{

AABB AABB::Transformed( const AABB& local, const Xform& xf )
{
	// Centre moves with the transform; the half size grows by |R| (Arvo's method).
	v3df center = xf.Xf( local.Center() );
	v3df half = local.HalfSize();
	v3df extent(
		fabsf( xf.basis.m[0][0] ) * half.x + fabsf( xf.basis.m[0][1] ) * half.y + fabsf( xf.basis.m[0][2] ) * half.z,
		fabsf( xf.basis.m[1][0] ) * half.x + fabsf( xf.basis.m[1][1] ) * half.y + fabsf( xf.basis.m[1][2] ) * half.z,
		fabsf( xf.basis.m[2][0] ) * half.x + fabsf( xf.basis.m[2][1] ) * half.y + fabsf( xf.basis.m[2][2] ) * half.z );
	return AABB( center - extent, center + extent );
}

#pragma region Sphere
int SphereShape::GetSupports( const v3df& direction, v3df* out, int maxCount ) const
{
	if ( maxCount < 1 ) return 0;
	out[0] = direction.normalize() * radius;
	return 1;
}

bool SphereShape::IntersectRay( const v3df& from, const v3df& direction, float maxDistance, float& distance, v3df& normal ) const
{
	float b = from.dot( direction );
	float c = from.dot( from ) - radius * radius;
	if ( c > 0.0f && b > 0.0f ) return false;
	float disc = b * b - c;
	if ( disc < 0.0f ) return false;
	float t = -b - sqrtf( disc );
	if ( t < 0.0f ) t = 0.0f;
	if ( t > maxDistance ) return false;
	distance = t;
	normal = ( from + direction * t ).normalize();
	return true;
}
#pragma endregion

#pragma region Box
v3df BoxShape::GetMomentOfInertia( float mass ) const
{
	float x = halfExtents.x * 2.0f, y = halfExtents.y * 2.0f, z = halfExtents.z * 2.0f;
	return v3df( mass / 12.0f * ( y * y + z * z ), mass / 12.0f * ( x * x + z * z ), mass / 12.0f * ( x * x + y * y ) );
}

int BoxShape::GetSupports( const v3df& direction, v3df* out, int maxCount ) const
{
	// Every corner whose projection is within a hair of the furthest one (1 corner, an edge, or a face).
	v3df corners[8];
	float best = -FLT_MAX;
	int i, count = 0;

	for ( i = 0; i < 8; i++ )
	{
		corners[i] = v3df( ( i & 1 ) ? halfExtents.x : -halfExtents.x, ( i & 2 ) ? halfExtents.y : -halfExtents.y, ( i & 4 ) ? halfExtents.z : -halfExtents.z );
		best = ( std::max )( best, corners[i].dot( direction ) );
	}

	float tolerance = 0.002f * ( halfExtents.x + halfExtents.y + halfExtents.z );
	for ( i = 0; i < 8 && count < maxCount; i++ )
	{
		if ( corners[i].dot( direction ) >= best - tolerance )
			out[count++] = corners[i];
	}
	return count;
}

bool BoxShape::IntersectRay( const v3df& from, const v3df& direction, float maxDistance, float& distance, v3df& normal ) const
{
	float tMin = 0.0f, tMax = maxDistance;
	int axisHit = -1;
	float sign = 1.0f;

	for ( int a = 0; a < 3; a++ )
	{
		float o = from[a], d = direction[a], h = halfExtents[a];
		if ( fabsf( d ) < 1e-8f )
		{
			if ( o < -h || o > h ) return false;
			continue;
		}
		float inv = 1.0f / d;
		float t1 = ( -h - o ) * inv;
		float t2 = ( h - o ) * inv;
		float s = -1.0f;
		if ( t1 > t2 ) { std::swap( t1, t2 ); s = 1.0f; }
		if ( t1 > tMin ) { tMin = t1; axisHit = a; sign = s; }
		if ( t2 < tMax ) tMax = t2;
		if ( tMin > tMax ) return false;
	}

	distance = tMin;
	normal = v3df( 0.0f, 0.0f, 0.0f );
	if ( axisHit >= 0 ) normal[axisHit] = sign;
	else normal = direction * -1.0f;   // started inside
	return true;
}
#pragma endregion

#pragma region Plane
bool PlaneShape::IntersectRay( const v3df& from, const v3df& direction, float maxDistance, float& distance, v3df& outNormal ) const
{
	float start = normal.dot( from ) - offset;
	if ( start <= 0.0f )
	{
		distance = 0.0f;
		outNormal = normal;
		return true;
	}
	float denom = normal.dot( direction );
	if ( denom >= -1e-8f ) return false;
	float t = -start / denom;
	if ( t > maxDistance ) return false;
	distance = t;
	outNormal = normal;
	return true;
}
#pragma endregion

#pragma region HeightField
HeightFieldShape::HeightFieldShape( int width, int depth, float cellSize, const std::vector<float>& heights ) :
	Shape( ShapeType::HeightField ), _width( width ), _depth( depth ), _cellSize( cellSize ), _heights( heights )
{
	if ( _width < 2 ) _width = 2;
	if ( _depth < 2 ) _depth = 2;
	_heights.resize( (size_t)_width * _depth, 0.0f );
	RecomputeBounds();
}

void HeightFieldShape::RecomputeBounds()
{
	float lo = FLT_MAX, hi = -FLT_MAX;
	for ( float h : _heights ) { lo = ( std::min )( lo, h ); hi = ( std::max )( hi, h ); }
	float hx = ( _width - 1 ) * _cellSize * 0.5f;
	float hz = ( _depth - 1 ) * _cellSize * 0.5f;
	_aabb = AABB( v3df( -hx, lo, -hz ), v3df( hx, hi, hz ) );
}

void HeightFieldShape::SetHeight( int x, int z, float height )
{
	if ( x < 0 || z < 0 || x >= _width || z >= _depth ) return;
	_heights[(size_t)z * _width + x] = height;
	RecomputeBounds();
}

v3df HeightFieldShape::GetVertex( int x, int z ) const
{
	return v3df( ( x - ( _width - 1 ) * 0.5f ) * _cellSize, GetSample( x, z ), ( z - ( _depth - 1 ) * 0.5f ) * _cellSize );
}

// Cell (x, z) is split along the diagonal from (x+1, z) to (x, z+1):
//   triangle 0 = v00, v01, v10;  triangle 1 = v10, v01, v11   (both wind so their normal points up)
bool HeightFieldShape::GetHeightAndNormal( float x, float z, float& height, v3df& normal ) const
{
	float gx = x / _cellSize + ( _width - 1 ) * 0.5f;
	float gz = z / _cellSize + ( _depth - 1 ) * 0.5f;
	if ( gx < 0.0f || gz < 0.0f || gx > (float)( _width - 1 ) || gz > (float)( _depth - 1 ) ) return false;

	int cx = ( std::min )( (int)gx, _width - 2 );
	int cz = ( std::min )( (int)gz, _depth - 2 );
	float fx = gx - cx, fz = gz - cz;

	v3df v00 = GetVertex( cx, cz ), v10 = GetVertex( cx + 1, cz ), v01 = GetVertex( cx, cz + 1 ), v11 = GetVertex( cx + 1, cz + 1 );
	v3df a, b, c;
	if ( fx + fz <= 1.0f ) { a = v00; b = v01; c = v10; }
	else { a = v10; b = v01; c = v11; }

	normal = ( b - a ).cross( c - a ).normalize();
	// plane: dot(normal, p - a) = 0  ->  y = a.y - (n.x (x - a.x) + n.z (z - a.z)) / n.y
	height = a.y - ( normal.x * ( x - a.x ) + normal.z * ( z - a.z ) ) / normal.y;
	(void)fx; (void)fz;
	return true;
}

void HeightFieldShape::CullTriangles( const AABB& box, const std::function<void( const v3df&, const v3df&, const v3df& )>& callback ) const
{
	float ox = ( _width - 1 ) * 0.5f, oz = ( _depth - 1 ) * 0.5f;
	int x0 = (int)floorf( box.minimum.x / _cellSize + ox ), x1 = (int)floorf( box.maximum.x / _cellSize + ox );
	int z0 = (int)floorf( box.minimum.z / _cellSize + oz ), z1 = (int)floorf( box.maximum.z / _cellSize + oz );
	x0 = ( std::max )( x0, 0 ); z0 = ( std::max )( z0, 0 );
	x1 = ( std::min )( x1, _width - 2 ); z1 = ( std::min )( z1, _depth - 2 );

	for ( int z = z0; z <= z1; z++ )
	{
		for ( int x = x0; x <= x1; x++ )
		{
			v3df v00 = GetVertex( x, z ), v10 = GetVertex( x + 1, z ), v01 = GetVertex( x, z + 1 ), v11 = GetVertex( x + 1, z + 1 );
			float lo = ( std::min )( ( std::min )( v00.y, v10.y ), ( std::min )( v01.y, v11.y ) );
			float hi = ( std::max )( ( std::max )( v00.y, v10.y ), ( std::max )( v01.y, v11.y ) );
			if ( hi < box.minimum.y || lo > box.maximum.y ) continue;
			callback( v00, v01, v10 );
			callback( v10, v01, v11 );
		}
	}
}

bool HeightFieldShape::RayCell( int cx, int cz, const v3df& from, const v3df& direction, float maxDistance, float& distance, v3df& normal ) const
{
	if ( cx < 0 || cz < 0 || cx > _width - 2 || cz > _depth - 2 ) return false;
	v3df v00 = GetVertex( cx, cz ), v10 = GetVertex( cx + 1, cz ), v01 = GetVertex( cx, cz + 1 ), v11 = GetVertex( cx + 1, cz + 1 );
	float t, best = maxDistance;
	bool hit = false;
	if ( RayTriangle( from, direction, v00, v01, v10, t ) && t <= best ) { best = t; normal = ( v01 - v00 ).cross( v10 - v00 ).normalize(); hit = true; }
	if ( RayTriangle( from, direction, v10, v01, v11, t ) && t <= best ) { best = t; normal = ( v01 - v10 ).cross( v11 - v10 ).normalize(); hit = true; }
	if ( hit ) distance = best;
	return hit;
}

bool HeightFieldShape::IntersectRay( const v3df& from, const v3df& direction, float maxDistance, float& distance, v3df& normal ) const
{
	// Walk the cells under the ray's ground track (2D DDA) and test each cell's two triangles.
	float ox = ( _width - 1 ) * 0.5f, oz = ( _depth - 1 ) * 0.5f;
	float gx = from.x / _cellSize + ox, gz = from.z / _cellSize + oz;
	float dx = direction.x / _cellSize, dz = direction.z / _cellSize;
	int cx = (int)floorf( gx ), cz = (int)floorf( gz );

	if ( fabsf( dx ) < 1e-9f && fabsf( dz ) < 1e-9f )
		return RayCell( cx, cz, from, direction, maxDistance, distance, normal );

	int stepX = dx > 0 ? 1 : -1, stepZ = dz > 0 ? 1 : -1;
	float tDeltaX = fabsf( dx ) > 1e-9f ? fabsf( 1.0f / dx ) : FLT_MAX;
	float tDeltaZ = fabsf( dz ) > 1e-9f ? fabsf( 1.0f / dz ) : FLT_MAX;
	float tMaxX = fabsf( dx ) > 1e-9f ? ( ( dx > 0 ? ( cx + 1 - gx ) : ( gx - cx ) ) * tDeltaX ) : FLT_MAX;
	float tMaxZ = fabsf( dz ) > 1e-9f ? ( ( dz > 0 ? ( cz + 1 - gz ) : ( gz - cz ) ) * tDeltaZ ) : FLT_MAX;
	float t = 0.0f;
	int guard = _width + _depth + 4;

	while ( t <= maxDistance && guard-- > 0 )
	{
		if ( RayCell( cx, cz, from, direction, maxDistance, distance, normal ) ) return true;
		if ( tMaxX < tMaxZ ) { t = tMaxX; tMaxX += tDeltaX; cx += stepX; }
		else { t = tMaxZ; tMaxZ += tDeltaZ; cz += stepZ; }
	}
	return false;
}
#pragma endregion

v3df ClosestPointOnTriangle( const v3df& p, const v3df& a, const v3df& b, const v3df& c )
{
	// Ericson, Real-Time Collision Detection 5.1.5
	v3df ab = b - a, ac = c - a, ap = p - a;
	float d1 = ab.dot( ap ), d2 = ac.dot( ap );
	if ( d1 <= 0.0f && d2 <= 0.0f ) return a;
	v3df bp = p - b;
	float d3 = ab.dot( bp ), d4 = ac.dot( bp );
	if ( d3 >= 0.0f && d4 <= d3 ) return b;
	float vc = d1 * d4 - d3 * d2;
	if ( vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f ) return a + ab * ( d1 / ( d1 - d3 ) );
	v3df cp = p - c;
	float d5 = ab.dot( cp ), d6 = ac.dot( cp );
	if ( d6 >= 0.0f && d5 <= d6 ) return c;
	float vb = d5 * d2 - d1 * d6;
	if ( vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f ) return a + ac * ( d2 / ( d2 - d6 ) );
	float va = d3 * d6 - d5 * d4;
	if ( va <= 0.0f && ( d4 - d3 ) >= 0.0f && ( d5 - d6 ) >= 0.0f ) return b + ( c - b ) * ( ( d4 - d3 ) / ( ( d4 - d3 ) + ( d5 - d6 ) ) );
	float denom = 1.0f / ( va + vb + vc );
	return a + ab * ( vb * denom ) + ac * ( vc * denom );
}

bool RayTriangle( const v3df& from, const v3df& direction, const v3df& a, const v3df& b, const v3df& c, float& t )
{
	v3df e1 = b - a, e2 = c - a;
	v3df p = direction.cross( e2 );
	float det = e1.dot( p );
	if ( fabsf( det ) < 1e-10f ) return false;
	float inv = 1.0f / det;
	v3df s = from - a;
	float u = s.dot( p ) * inv;
	if ( u < 0.0f || u > 1.0f ) return false;
	v3df q = s.cross( e1 );
	float v = direction.dot( q ) * inv;
	if ( v < 0.0f || u + v > 1.0f ) return false;
	t = e2.dot( q ) * inv;
	return t >= 0.0f;
}

}
