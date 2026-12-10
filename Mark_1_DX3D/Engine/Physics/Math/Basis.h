#pragma once
#ifndef PHYSICS_BASIS_H
#define PHYSICS_BASIS_H

#include <cmath>
#include "Vector.h"
#include "Quaternion.h"

namespace Physics
{
	// A 3x3 rotation/inertia matrix, row-major (m[row][column]), the same role as Godot's Basis.
	// Used by the rigid-body world for shape transforms and the world-space inverse inertia tensor.
	struct Basis
	{
		float m[3][3];

		Basis() { SetIdentity(); }
		Basis( float a, float b, float c, float d, float e, float f, float g, float h, float i )
		{
			m[0][0] = a; m[0][1] = b; m[0][2] = c;
			m[1][0] = d; m[1][1] = e; m[1][2] = f;
			m[2][0] = g; m[2][1] = h; m[2][2] = i;
		}

		void SetIdentity() { m[0][0] = 1; m[0][1] = 0; m[0][2] = 0; m[1][0] = 0; m[1][1] = 1; m[1][2] = 0; m[2][0] = 0; m[2][1] = 0; m[2][2] = 1; }

		static Basis Diagonal( const v3df& d ) { return Basis( d.x, 0, 0, 0, d.y, 0, 0, 0, d.z ); }

		// Same convention as CalculateTransformMatrix in Matrix4.h (r = w).
		static Basis FromQuaternion( const Quaternion& q )
		{
			return Basis(
				1 - 2 * q.j * q.j - 2 * q.k * q.k, 2 * q.i * q.j - 2 * q.r * q.k,     2 * q.i * q.k + 2 * q.r * q.j,
				2 * q.i * q.j + 2 * q.r * q.k,     1 - 2 * q.i * q.i - 2 * q.k * q.k, 2 * q.j * q.k - 2 * q.r * q.i,
				2 * q.i * q.k - 2 * q.r * q.j,     2 * q.j * q.k + 2 * q.r * q.i,     1 - 2 * q.i * q.i - 2 * q.j * q.j );
		}

		v3df Column( int c ) const { return v3df( m[0][c], m[1][c], m[2][c] ); }
		v3df Row( int r ) const { return v3df( m[r][0], m[r][1], m[r][2] ); }

		v3df Xform( const v3df& v ) const
		{
			return v3df( m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z,
						 m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
						 m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z );
		}

		// Transpose times v (the inverse for a pure rotation).
		v3df XformInv( const v3df& v ) const
		{
			return v3df( m[0][0] * v.x + m[1][0] * v.y + m[2][0] * v.z,
						 m[0][1] * v.x + m[1][1] * v.y + m[2][1] * v.z,
						 m[0][2] * v.x + m[1][2] * v.y + m[2][2] * v.z );
		}

		Basis operator*( const Basis& b ) const
		{
			Basis r;
			for ( int i = 0; i < 3; i++ )
				for ( int j = 0; j < 3; j++ )
					r.m[i][j] = m[i][0] * b.m[0][j] + m[i][1] * b.m[1][j] + m[i][2] * b.m[2][j];
			return r;
		}

		Basis operator+( const Basis& b ) const
		{
			Basis r;
			for ( int i = 0; i < 3; i++ )
				for ( int j = 0; j < 3; j++ )
					r.m[i][j] = m[i][j] + b.m[i][j];
			return r;
		}

		Basis operator*( float s ) const
		{
			Basis r;
			for ( int i = 0; i < 3; i++ )
				for ( int j = 0; j < 3; j++ )
					r.m[i][j] = m[i][j] * s;
			return r;
		}

		Basis Transposed() const
		{
			return Basis( m[0][0], m[1][0], m[2][0], m[0][1], m[1][1], m[2][1], m[0][2], m[1][2], m[2][2] );
		}

		// Outer product a * b^T.
		static Basis Outer( const v3df& a, const v3df& b )
		{
			return Basis( a.x * b.x, a.x * b.y, a.x * b.z, a.y * b.x, a.y * b.y, a.y * b.z, a.z * b.x, a.z * b.y, a.z * b.z );
		}
	};

	// A rigid transform: x' = basis * x + origin.
	struct Xform
	{
		Basis basis;
		v3df origin;

		v3df Xf( const v3df& p ) const { return basis.Xform( p ) + origin; }
		v3df XfInv( const v3df& p ) const { return basis.XformInv( p - origin ); }
		Xform operator*( const Xform& b ) const { Xform r; r.basis = basis * b.basis; r.origin = Xf( b.origin ); return r; }
	};

	// Unit quaternion for a rotation of `angle` radians about the unit `axis`.
	inline Quaternion QuaternionFromAxisAngle( const v3df& axis, float angle )
	{
		float s = sinf( angle * 0.5f );
		return Quaternion( cosf( angle * 0.5f ), axis.x * s, axis.y * s, axis.z * s );
	}

	// a * b (apply b first, then a).
	inline Quaternion QuaternionMultiply( const Quaternion& a, const Quaternion& b )
	{
		Quaternion r = a;
		r *= b;
		return r;
	}

	// Any unit vector perpendicular to n.
	inline v3df AnyPerpendicular( const v3df& n )
	{
		v3df t = fabsf( n.x ) < 0.57f ? v3df( 1.0f, 0.0f, 0.0f ) : v3df( 0.0f, 1.0f, 0.0f );
		return t.cross( n ).normalize();
	}

	inline float Clampf( float v, float lo, float hi ) { return v < lo ? lo : ( v > hi ? hi : v ); }
}

#endif
