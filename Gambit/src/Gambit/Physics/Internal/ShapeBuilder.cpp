#include "gbpch.h"

#include "Gambit/Physics/Internal/ShapeBuilder.h"

#include <Jolt/Jolt.h>

#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Core/Hash.h"
#include "Gambit/ECS/EventQueue.h"
#include "Gambit/Physics/Internal/JoltConversions.h"
#include "Gambit/Renderer/MeshSource.h"

#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>

namespace Gambit
{
	namespace
	{
		// Smaller than a millimetre or larger than ten kilometres is no shape a simulation can handle.
		constexpr float MinSize = 0.001f;
		constexpr float MaxSize = 10000.0f;
		constexpr size_t MaxHullPoints = 100'000;
		constexpr size_t MaxColliders = 1024;

		[[nodiscard]] bool IsUsable(const glm::vec3& point)
		{
			return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z)
				&& std::max({ std::abs(point.x), std::abs(point.y), std::abs(point.z) }) <= MaxSize;
		}

		[[nodiscard]] Result<float> CheckSize(float size, std::string_view what)
		{
			// Written so that NaN fails.
			if (!(size >= MinSize && size <= MaxSize))
			{
				return Error::Format("{} is {}, not between {} and {}", what, size, MinSize, MaxSize);
			}
			return size;
		}

		template<typename Settings>
		[[nodiscard]] Result<JPH::ShapeRefC> Create(const Settings& settings)
		{
			const JPH::ShapeSettings::ShapeResult result = settings.Create();
			if (result.HasError())
			{
				return Error::Format("the shape cannot be made: {}", result.GetError().c_str());
			}
			return JPH::ShapeRefC(result.Get());
		}

		[[nodiscard]] Result<const MeshData*> LoadMesh(UUID handle, AssetManager* assets, Ref<MeshSource>& holder)
		{
			if (!handle.IsValid())
			{
				return Error("no mesh is set");
			}
			if (assets == nullptr)
			{
				return Error("meshes cannot be loaded without a project");
			}
			Result<Ref<Asset>> asset = assets->LoadAsset(handle);
			if (!asset)
			{
				return Error::Format("mesh {}: {}", handle.ToString(), asset.GetError().Message);
			}
			if ((*asset)->GetType() != AssetType::Mesh)
			{
				return Error::Format("asset {} is not a mesh", handle.ToString());
			}
			holder = std::static_pointer_cast<MeshSource>(*asset);
			return &holder->GetData();
		}

		// A hull needs four points that do not lie in one plane, at least MinSize apart: Jolt's builder asserts or
		// makes nonsense of flatter input.
		[[nodiscard]] bool SpansAVolume(const JPH::Array<JPH::Vec3>& points)
		{
			const JPH::Vec3 first = points.front();
			const auto farthest = [&points](const auto& distance) {
				JPH::Vec3 best = points.front();
				for (const JPH::Vec3 point : points)
				{
					if (distance(point) > distance(best))
					{
						best = point;
					}
				}
				return best;
			};
			const JPH::Vec3 second = farthest([first](JPH::Vec3 p) { return (p - first).Length(); });
			if (!((second - first).Length() >= MinSize))
			{
				return false;
			}
			const JPH::Vec3 line = (second - first).Normalized();
			const auto fromLine = [first, line](JPH::Vec3 p) {
				const JPH::Vec3 offset = p - first;
				return (offset - line * offset.Dot(line)).Length();
			};
			const JPH::Vec3 third = farthest(fromLine);
			if (!(fromLine(third) >= MinSize))
			{
				return false;
			}
			const JPH::Vec3 normal = (second - first).Cross(third - first).Normalized();
			const auto fromPlane = [first, normal](JPH::Vec3 p) { return std::abs((p - first).Dot(normal)); };
			return fromPlane(farthest(fromPlane)) >= MinSize;
		}

		[[nodiscard]] Result<JPH::ShapeRefC> BuildHull(const ColliderInput& collider, AssetManager* assets)
		{
			Ref<MeshSource> mesh;
			const std::vector<glm::vec3>* source = &collider.Points;
			if (collider.Mesh.IsValid())
			{
				const Result<const MeshData*> data = LoadMesh(collider.Mesh, assets, mesh);
				if (!data)
				{
					return data.GetError();
				}
				source = &(*data)->Positions;
			}
			if (source->size() < 4 || source->size() > MaxHullPoints)
			{
				return Error::Format("a convex hull needs 4 to {} points, not {}", MaxHullPoints, source->size());
			}
			JPH::Array<JPH::Vec3> points;
			points.reserve(source->size());
			for (const glm::vec3& point : *source)
			{
				const glm::vec3 scaled = point * collider.Scale;
				if (!IsUsable(scaled))
				{
					return Error("a point of the convex hull is not finite or too large");
				}
				points.push_back(ToJolt(scaled));
			}
			if (!SpansAVolume(points))
			{
				return Error("the points of the convex hull lie in a plane, a line or a point");
			}
			return Create(JPH::ConvexHullShapeSettings(points));
		}

		[[nodiscard]] Result<JPH::ShapeRefC> BuildMesh(const ColliderInput& collider, AssetManager* assets)
		{
			Ref<MeshSource> mesh;
			const Result<const MeshData*> data = LoadMesh(collider.Mesh, assets, mesh);
			if (!data)
			{
				return data.GetError();
			}
			JPH::VertexList vertices;
			vertices.reserve((*data)->Positions.size());
			for (const glm::vec3& position : (*data)->Positions)
			{
				const glm::vec3 scaled = position * collider.Scale;
				if (!IsUsable(scaled))
				{
					return Error("a vertex of the mesh is not finite or too large");
				}
				vertices.emplace_back(scaled.x, scaled.y, scaled.z);
			}
			// An odd number of mirrored axes turns the triangles inside out.
			const bool mirrored = collider.Scale.x * collider.Scale.y * collider.Scale.z < 0.0f;
			JPH::IndexedTriangleList triangles;
			const std::vector<uint32_t>& indices = (*data)->Indices;
			triangles.reserve(indices.size() / 3);
			for (size_t i = 0; i + 2 < indices.size(); i += 3)
			{
				const uint32_t a = indices[i];
				uint32_t b = indices[i + 1];
				uint32_t c = indices[i + 2];
				if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size())
				{
					return Error("an index of the mesh is out of range");
				}
				if (mirrored)
				{
					std::swap(b, c);
				}
				triangles.emplace_back(a, b, c, 0);
			}
			if (triangles.empty())
			{
				return Error("the mesh has no triangles");
			}
			// The constructor removes degenerate and duplicate triangles.
			const JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles));
			if (settings.mIndexedTriangles.empty())
			{
				return Error("every triangle of the mesh is degenerate");
			}
			return Create(settings);
		}

		// The collider's shape in its own space.
		[[nodiscard]] Result<JPH::ShapeRefC> BuildPrimitive(const ColliderInput& collider, AssetManager* assets)
		{
			const glm::vec3 scale = glm::abs(collider.Scale);
			const float side = std::max(scale.x, scale.z); // capsules and cylinders stay round
			switch (collider.Kind)
			{
				case ColliderKind::Box:
				{
					const glm::vec3 half = glm::abs(collider.HalfExtents) * scale;
					const std::array<Result<float>, 3> sizes = { CheckSize(half.x, "the box's half extent X"),
						                                         CheckSize(half.y, "the box's half extent Y"),
						                                         CheckSize(half.z, "the box's half extent Z") };
					for (const Result<float>& size : sizes)
					{
						if (!size)
						{
							return size.GetError();
						}
					}
					const float smallest = std::min({ half.x, half.y, half.z });
					return Create(
						JPH::BoxShapeSettings(ToJolt(half), std::min(JPH::cDefaultConvexRadius, smallest * 0.5f)));
				}
				case ColliderKind::Sphere:
				{
					const Result<float> radius =
						CheckSize(collider.Radius * std::max({ scale.x, scale.y, scale.z }), "the sphere's radius");
					if (!radius)
					{
						return radius.GetError();
					}
					return Create(JPH::SphereShapeSettings(*radius));
				}
				case ColliderKind::Capsule:
				case ColliderKind::Cylinder:
				{
					const Result<float> radius = CheckSize(collider.Radius * side, "the radius");
					const Result<float> half = CheckSize(collider.HalfHeight * scale.y, "the half height");
					if (!radius)
					{
						return radius.GetError();
					}
					if (!half)
					{
						return half.GetError();
					}
					if (collider.Kind == ColliderKind::Capsule)
					{
						return Create(JPH::CapsuleShapeSettings(*half, *radius));
					}
					return Create(JPH::CylinderShapeSettings(
						*half, *radius, std::min(JPH::cDefaultConvexRadius, std::min(*half, *radius) * 0.5f)));
				}
				case ColliderKind::ConvexHull:
					return BuildHull(collider, assets);
				case ColliderKind::Mesh:
					return BuildMesh(collider, assets);
			}
			return Error("unknown collider");
		}
	}

	uint64_t HashColliders(std::span<const ColliderInput> colliders)
	{
		Hasher hasher("Gambit.Physics.Colliders"_hash);
		for (const ColliderInput& collider : colliders)
		{
			HashEventFields(
				hasher, collider.Kind, collider.Entity, collider.Position, collider.Rotation, collider.Scale,
				collider.HalfExtents, collider.Radius, collider.HalfHeight, collider.Mesh, collider.Points);
		}
		return hasher.Digest();
	}

	Result<JPH::ShapeRefC> BuildShape(std::span<const ColliderInput> colliders, AssetManager* assets)
	{
		if (colliders.size() > MaxColliders)
		{
			return Error::Format("a body can have at most {} colliders", MaxColliders);
		}
		JPH::StaticCompoundShapeSettings compound;
		for (const ColliderInput& collider : colliders)
		{
			if (!IsUsable(collider.Position) || !IsUsable(collider.Scale))
			{
				return Error("the offset or scale of a collider is not finite or too large");
			}
			const float length = glm::length(collider.Rotation);
			if (!std::isfinite(length) || length < 1.0e-3f)
			{
				return Error("the rotation of a collider is not a rotation");
			}
			Result<JPH::ShapeRefC> shape = BuildPrimitive(collider, assets);
			if (!shape)
			{
				return shape;
			}
			const JPH::Vec3 position = ToJolt(collider.Position);
			const JPH::Quat rotation = ToJolt(glm::normalize(collider.Rotation));
			if (colliders.size() == 1)
			{
				if (collider.Position == glm::vec3(0.0f) && collider.Rotation == glm::quat(1.0f, 0.0f, 0.0f, 0.0f))
				{
					return shape;
				}
				return Create(JPH::RotatedTranslatedShapeSettings(position, rotation, *shape));
			}
			compound.AddShape(position, rotation, *shape);
		}
		if (colliders.empty())
		{
			return Error("a body needs a collider");
		}
		return Create(compound);
	}
}
