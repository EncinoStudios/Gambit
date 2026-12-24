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
			const size_t end = name.find_last_not_of("0123456789") + 1; // 0 when there is nothing else
			if (end == name.size() || end == 0)
			{
				return name;
			}
			return name.substr(0, name[end - 1] == '.' ? end - 1 : end);
		}

		// The size of the node, which physics multiplies the numbers of a collider with (a sphere's radius with the
		// largest axis, a capsule's with the larger one of X and Z and its height with Y). A node without a size has no
		// shape, whatever the numbers are.
		glm::vec3 SizeOf(const ModelNode& node)
		{
			const glm::vec3 size = glm::abs(node.Scale);
			return glm::mix(size, glm::vec3(1.0f), glm::lessThanEqual(size, glm::vec3(0.0f)));
		}

		// How far the vertices are from `center` at most, at the node's size; across `axis` when one is given.
		float FindRadius(const MeshData& mesh, const glm::vec3& center, const glm::vec3& size, int axis = -1)
		{
			float squared = MinHalfSize * MinHalfSize;
			for (const glm::vec3& position : mesh.Positions)
			{
				glm::vec3 offset = (position - center) * size;
				if (axis >= 0)
				{
					offset[axis] = 0.0f;
				}
				squared = std::max(squared, glm::dot(offset, offset));
			}
			return std::sqrt(squared);
		}

		SphereColliderComponent FitSphere(const ModelNode& node, const MeshData& mesh, const glm::vec3& center)
		{
			const glm::vec3 size = SizeOf(node);
			return { FindRadius(mesh, center, size) / std::max({ size.x, size.y, size.z }), center };
		}

		// Along the longest side of the box around the vertices, at the node's size.
		void FitCapsule(ModelNode& node, const MeshData& mesh, const glm::vec3& center, const glm::vec3& half)
		{
			const glm::vec3 size = SizeOf(node);
			const glm::vec3 side = half * size;
			const int axis = side.y >= side.x && side.y >= side.z ? 1 : (side.x >= side.z ? 0 : 2);
			const float radius = FindRadius(mesh, center, size, axis);
			const float halfHeight = side[axis] - radius;
			if (halfHeight < MinHalfSize)
			{
				node.SphereCollider = FitSphere(node, mesh, center); // no straight part
				return;
			}
			CapsuleColliderComponent capsule;
			capsule.Radius = radius / std::max(size.x, size.z);
			capsule.HalfHeight = halfHeight / size.y;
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
		const glm::vec3 half = glm::max(0.5f * (mesh.Bounds.Max - mesh.Bounds.Min), MinHalfSize / SizeOf(node));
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
				node.SphereCollider = FitSphere(node, mesh, center);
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
