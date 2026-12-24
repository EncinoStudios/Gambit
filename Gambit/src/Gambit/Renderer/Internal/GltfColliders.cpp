#include "gbpch.h"

#include "Gambit/Renderer/Internal/GltfColliders.h"

namespace Gambit::Internal
{
	namespace
	{
		// Half of the smallest size a shape may have: a proxy that is flat in one direction still collides.
		constexpr float MinHalfSize = 0.001f;

		struct Suffix
		{
			std::string_view Text;
			ColliderSuffix Kind;
		};

		constexpr std::array<Suffix, 5> Suffixes = { {
			{ "_COL", ColliderSuffix::Mesh },
			{ "_CONVEXCOL", ColliderSuffix::Convex },
			{ "_BOXCOL", ColliderSuffix::Box },
			{ "_SPHERECOL", ColliderSuffix::Sphere },
			{ "_CAPSULECOL", ColliderSuffix::Capsule },
		} };

		std::string_view WithoutNumber(std::string_view name)
		{
			const size_t dot = name.find_last_of('.');
			if (dot == std::string_view::npos || dot + 1 == name.size()
			    || !std::ranges::all_of(name.substr(dot + 1), [](char c) { return c >= '0' && c <= '9'; }))
			{
				return name;
			}
			return name.substr(0, dot);
		}

		SphereColliderComponent FitSphere(const MeshData& mesh, const glm::vec3& center)
		{
			float squared = MinHalfSize * MinHalfSize;
			for (const glm::vec3& position : mesh.Positions)
			{
				squared = std::max(squared, glm::dot(position - center, position - center));
			}
			return { std::sqrt(squared), center };
		}

		// Along the longest side of the box around the vertices.
		void FitCapsule(ModelNode& node, const MeshData& mesh, const glm::vec3& center, const glm::vec3& half)
		{
			const int axis = half.y >= half.x && half.y >= half.z ? 1 : (half.x >= half.z ? 0 : 2);
			float squared = MinHalfSize * MinHalfSize;
			for (const glm::vec3& position : mesh.Positions)
			{
				glm::vec3 offset = position - center;
				offset[axis] = 0.0f;
				squared = std::max(squared, glm::dot(offset, offset));
			}
			const float radius = std::sqrt(squared);
			const float halfHeight = half[axis] - radius;
			if (halfHeight < MinHalfSize)
			{
				node.SphereCollider = FitSphere(mesh, center); // no straight part
				return;
			}
			CapsuleColliderComponent capsule;
			capsule.Radius = radius;
			capsule.HalfHeight = halfHeight;
			capsule.Offset = center;
			// The capsule of the engine is along Y.
			const float quarter = std::sqrt(0.5f);
			if (axis == 0)
			{
				capsule.Rotation = glm::quat(quarter, 0.0f, 0.0f, -quarter);
			}
			else if (axis == 2)
			{
				capsule.Rotation = glm::quat(quarter, quarter, 0.0f, 0.0f);
			}
			node.CapsuleCollider = capsule;
		}
	}

	std::optional<ColliderSuffix> FindColliderSuffix(std::string_view name)
	{
		const std::string_view plain = WithoutNumber(name);
		for (const Suffix& suffix : Suffixes)
		{
			if (plain.ends_with(suffix.Text))
			{
				return suffix.Kind;
			}
		}
		return std::nullopt;
	}

	void MakeCollider(ModelNode& node, ColliderSuffix suffix, const MeshData& mesh, LoadReport& report)
	{
		const glm::vec3 center = 0.5f * (mesh.Bounds.Min + mesh.Bounds.Max);
		const glm::vec3 half = glm::max(0.5f * (mesh.Bounds.Max - mesh.Bounds.Min), glm::vec3(MinHalfSize));
		switch (suffix)
		{
			case ColliderSuffix::Mesh:
				node.MeshCollider = MeshColliderComponent{ .Mesh = node.Mesh };
				break;
			case ColliderSuffix::Convex:
			{
				ConvexHullColliderComponent hull;
				hull.Mesh = node.Mesh;
				node.HullCollider = std::move(hull);
				break;
			}
			case ColliderSuffix::Box:
				node.BoxCollider = BoxColliderComponent{ .HalfExtents = half, .Offset = center };
				break;
			case ColliderSuffix::Sphere:
				node.SphereCollider = FitSphere(mesh, center);
				break;
			case ColliderSuffix::Capsule:
				FitCapsule(node, mesh, center, half);
				break;
		}
		if (!mesh.Morphs.empty())
		{
			report.Warn("", std::format("the collider '{}' keeps its shape: morph targets do not collide", node.Name));
		}
		node.Mesh = {};
		node.MorphWeights.clear();
	}
}
