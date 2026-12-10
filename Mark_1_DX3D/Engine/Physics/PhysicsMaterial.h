#pragma once
#ifndef PHYSICS_MATERIAL_H
#define PHYSICS_MATERIAL_H

#include <cmath>

namespace Physics
{
	// Ground surface kinds for tyres (GODOT_PHYSICS_AND_FOLIAGE_REFERENCE A8 / A15.7: "use a surface-type table").
	enum class SurfaceType
	{
		Default = 0,
		Asphalt,
		Wet,
		Gravel,
		Grass,
		Snow,
		Ice,
		Count
	};

	// Tyre grip multiplier for a surface (asphalt 1.0, wet 0.7, gravel 0.6, grass 0.45, snow 0.3, ice 0.1).
	inline float SurfaceFriction( SurfaceType surface )
	{
		static const float table[(int)SurfaceType::Count] = { 1.0f, 1.0f, 0.7f, 0.6f, 0.45f, 0.3f, 0.1f };
		int index = (int)surface;
		return ( index >= 0 && index < (int)SurfaceType::Count ) ? table[index] : 1.0f;
	}

	// Godot's PhysicsMaterial (scene/resources/physics_material.h).
	//   friction: combined with the MIN rule;  bounce: combined with the ADD rule, clamped to [0, 1].
	//   rough     = "my friction wins": stored negated, so min() always picks it, abs() restores the size.
	//   absorbent = "I reduce the other surface's bounce": stored negated, so it is subtracted in the sum.
	// Rigid-body contacts use friction/bounce; vehicle tyres use `surface` instead (see SurfaceFriction).
	struct PhysicsMaterial
	{
		float friction = 1.0f;
		float bounce = 0.0f;
		bool rough = false;
		bool absorbent = false;
		SurfaceType surface = SurfaceType::Default;

		float ComputedFriction() const { return rough ? -friction : friction; }
		float ComputedBounce() const { return absorbent ? -bounce : bounce; }

		static float CombineFriction( const PhysicsMaterial& a, const PhysicsMaterial& b )
		{
			float fa = a.ComputedFriction();
			float fb = b.ComputedFriction();
			return fabsf( fa < fb ? fa : fb );
		}

		static float CombineBounce( const PhysicsMaterial& a, const PhysicsMaterial& b )
		{
			float sum = a.ComputedBounce() + b.ComputedBounce();
			return sum < 0.0f ? 0.0f : ( sum > 1.0f ? 1.0f : sum );
		}
	};
}

#endif
