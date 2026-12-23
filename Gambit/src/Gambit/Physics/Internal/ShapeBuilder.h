#pragma once

// Jolt.h comes before every other Jolt header.
#include <Jolt/Jolt.h>

#include "Gambit/Core/Result.h"
#include "Gambit/Core/UUID.h"
#include "Gambit/Math/Math.h"

#include <Jolt/Physics/Collision/Shape/Shape.h>

#include <cstdint>
#include <span>
#include <vector>

namespace Gambit
{
	class AssetManager;

	enum class ColliderKind : uint8_t
	{
		Box,
		Sphere,
		Capsule,
		Cylinder,
		ConvexHull,
		Mesh
	};

	// One collider of a body, placed in the body's space, with the scale that applies to it (D-100).
	struct ColliderInput
	{
		ColliderKind Kind = ColliderKind::Box;
		UUID Entity; // the entity of the collider
		glm::vec3 Position{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		glm::vec3 Scale{ 1.0f };
		glm::vec3 HalfExtents{ 0.5f }; // box
		float Radius = 0.5f;           // sphere, capsule, cylinder
		float HalfHeight = 0.5f;       // capsule, cylinder
		UUID Mesh;                     // convex hull, mesh
		std::vector<glm::vec3> Points; // convex hull without a mesh
	};

	// Changes when anything that the shape of these colliders depends on changes.
	[[nodiscard]] uint64_t HashColliders(std::span<const ColliderInput> colliders);

	// The Jolt shape of a body's colliders (at least one), relative to the body. Fails, saying why, for content that no
	// shape can be made of: values that are not finite or out of range, degenerate hulls and meshes, a missing mesh.
	[[nodiscard]] Result<JPH::ShapeRefC> BuildShape(std::span<const ColliderInput> colliders, AssetManager* assets);
}
