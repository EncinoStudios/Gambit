#include "gbpch.h"

#include "Gambit/Physics/PhysicsWorld.h"

#include <Jolt/Jolt.h>

#include "Gambit/Physics/Internal/JoltConversions.h"
#include "Gambit/Physics/Internal/PhysicsWorldImpl.h"

#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>

#include <tuple>

// Ray casts, shape casts and overlaps (D-103). Jolt reports hits in an order that depends on its broad phase trees, so
// every hit is collected and sorted by what it is.

namespace Gambit
{
	namespace
	{
		constexpr float MinSize = 0.001f;
		constexpr float MaxSize = 10000.0f;

		class LayerMaskFilter final : public JPH::ObjectLayerFilter
		{
		public:
			explicit LayerMaskFilter(uint32_t mask)
				: m_Mask(mask)
			{}

			[[nodiscard]] bool ShouldCollide(JPH::ObjectLayer layer) const override
			{
				return ((m_Mask >> (layer / 2u)) & 1u) != 0;
			}

		private:
			uint32_t m_Mask;
		};

		class SeenBodies final : public JPH::BodyFilter
		{
		public:
			explicit SeenBodies(const QueryFilter& filter)
				: m_Filter(filter)
			{}

			[[nodiscard]] bool ShouldCollideLocked(const JPH::Body& body) const override
			{
				return (m_Filter.IncludeSensors || !body.IsSensor())
					&& !(m_Filter.Ignore.IsValid() && body.GetUserData() == m_Filter.Ignore.GetValue());
			}

		private:
			const QueryFilter& m_Filter;
		};

		struct SortableHit
		{
			RayHit Hit;
			uint32_t SubShape = 0;
		};

		[[nodiscard]] std::vector<RayHit> Sorted(std::vector<SortableHit>& hits)
		{
			std::ranges::sort(hits, [](const SortableHit& a, const SortableHit& b) {
				return std::tuple(a.Hit.Distance, a.Hit.Entity, a.SubShape)
					< std::tuple(b.Hit.Distance, b.Hit.Entity, b.SubShape);
			});
			std::vector<RayHit> result;
			result.reserve(hits.size());
			for (const SortableHit& hit : hits)
			{
				result.push_back(hit.Hit);
			}
			return result;
		}

		// The direction of a query, normalized; nothing for arguments that make no query.
		[[nodiscard]] std::optional<glm::vec3>
		CheckRay(const glm::vec3& origin, const glm::vec3& direction, float maxDistance)
		{
			const float length = glm::length(direction);
			if (!IsUsablePosition(origin) || !(length > 1.0e-6f) || !std::isfinite(length) || !(maxDistance > 0.0f)
			    || maxDistance > PhysicsWorld::MaxQueryDistance)
			{
				return std::nullopt;
			}
			return direction / length;
		}

		[[nodiscard]] bool IsSize(float size)
		{
			return size >= MinSize && size <= MaxSize;
		}

		[[nodiscard]] JPH::RefConst<JPH::Shape> MakeQueryShape(const QueryShape& shape)
		{
			switch (shape.Kind)
			{
				case QueryShape::Type::Sphere:
					if (IsSize(shape.Radius))
					{
						return new JPH::SphereShape(shape.Radius);
					}
					break;
				case QueryShape::Type::Capsule:
					if (IsSize(shape.Radius) && IsSize(shape.HalfHeight))
					{
						return new JPH::CapsuleShape(shape.HalfHeight, shape.Radius);
					}
					break;
				case QueryShape::Type::Box:
				{
					const glm::vec3& half = shape.HalfExtents;
					if (IsSize(half.x) && IsSize(half.y) && IsSize(half.z))
					{
						const float smallest = std::min({ half.x, half.y, half.z });
						return new JPH::BoxShape(ToJolt(half), std::min(JPH::cDefaultConvexRadius, smallest * 0.5f));
					}
					break;
				}
			}
			return nullptr;
		}

		[[nodiscard]] std::optional<glm::quat> CheckRotation(const glm::quat& rotation)
		{
			const float length = glm::length(rotation);
			if (!std::isfinite(length) || length < 1.0e-3f)
			{
				return std::nullopt;
			}
			return rotation / length;
		}
	}

	std::vector<RayHit> PhysicsWorld::RaycastAll(
		const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const QueryFilter& filter) const
	{
		const std::optional<glm::vec3> unit = CheckRay(origin, direction, maxDistance);
		if (!unit || m_Impl->System == nullptr)
		{
			return {};
		}
		const JPH::PhysicsSystem& system = *m_Impl->System;
		const JPH::RRayCast ray(ToJolt(origin), ToJolt(*unit * maxDistance));
		JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
		system.GetNarrowPhaseQueryNoLock().CastRay(
			ray, JPH::RayCastSettings(), collector, {}, LayerMaskFilter(filter.LayerMask), SeenBodies(filter));

		std::vector<SortableHit> hits;
		hits.reserve(collector.mHits.size());
		for (const JPH::RayCastResult& result : collector.mHits)
		{
			const JPH::BodyLockRead lock(system.GetBodyLockInterfaceNoLock(), result.mBodyID);
			if (!lock.Succeeded())
			{
				continue;
			}
			const JPH::Body& body = lock.GetBody();
			const JPH::RVec3 point = ray.GetPointOnRay(result.mFraction);
			RayHit hit;
			hit.Entity = UUID(body.GetUserData());
			hit.Point = ToGlm(JPH::Vec3(point));
			hit.Fraction = result.mFraction;
			hit.Distance = result.mFraction * maxDistance;
			hit.Normal =
				result.mFraction > 0.0f ? ToGlm(body.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, point)) : -*unit;
			hits.push_back({ hit, result.mSubShapeID2.GetValue() });
		}
		return Sorted(hits);
	}

	std::optional<RayHit> PhysicsWorld::Raycast(
		const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const QueryFilter& filter) const
	{
		const std::vector<RayHit> hits = RaycastAll(origin, direction, maxDistance, filter);
		return hits.empty() ? std::nullopt : std::optional(hits.front());
	}

	std::optional<RayHit> PhysicsWorld::ShapeCast(
		const QueryShape& shape, const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
		const QueryFilter& filter) const
	{
		const std::optional<glm::vec3> unit = CheckRay(origin, direction, maxDistance);
		const std::optional<glm::quat> rotation = CheckRotation(shape.Rotation);
		if (!unit || !rotation || m_Impl->System == nullptr)
		{
			return std::nullopt;
		}
		const JPH::RefConst<JPH::Shape> volume = MakeQueryShape(shape);
		if (volume == nullptr)
		{
			return std::nullopt;
		}
		const JPH::PhysicsSystem& system = *m_Impl->System;
		const JPH::RShapeCast cast = JPH::RShapeCast::sFromWorldTransform(
			volume, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sRotationTranslation(ToJolt(*rotation), ToJolt(origin)),
			ToJolt(*unit * maxDistance));
		JPH::ShapeCastSettings settings;
		settings.mReturnDeepestPoint = true;
		JPH::AllHitCollisionCollector<JPH::CastShapeCollector> collector;
		const JPH::RVec3 base = ToJolt(origin);
		system.GetNarrowPhaseQueryNoLock().CastShape(
			cast, settings, base, collector, {}, LayerMaskFilter(filter.LayerMask), SeenBodies(filter));

		std::vector<SortableHit> hits;
		hits.reserve(collector.mHits.size());
		for (const JPH::ShapeCastResult& result : collector.mHits)
		{
			const JPH::BodyLockRead lock(system.GetBodyLockInterfaceNoLock(), result.mBodyID2);
			if (!lock.Succeeded())
			{
				continue;
			}
			RayHit hit;
			hit.Entity = UUID(lock.GetBody().GetUserData());
			hit.Point = ToGlm(JPH::Vec3(base) + result.mContactPointOn2);
			hit.Fraction = result.mFraction;
			hit.Distance = result.mFraction * maxDistance;
			const JPH::Vec3 axis = result.mPenetrationAxis;
			hit.Normal = axis.LengthSq() > 1.0e-12f ? ToGlm(-axis.Normalized()) : -*unit;
			hits.push_back({ hit, result.mSubShapeID2.GetValue() });
		}
		const std::vector<RayHit> sorted = Sorted(hits);
		return sorted.empty() ? std::nullopt : std::optional(sorted.front());
	}

	std::vector<UUID>
	PhysicsWorld::Overlap(const QueryShape& shape, const glm::vec3& position, const QueryFilter& filter) const
	{
		const std::optional<glm::quat> rotation = CheckRotation(shape.Rotation);
		if (!IsUsablePosition(position) || !rotation || m_Impl->System == nullptr)
		{
			return {};
		}
		const JPH::RefConst<JPH::Shape> volume = MakeQueryShape(shape);
		if (volume == nullptr)
		{
			return {};
		}
		const JPH::PhysicsSystem& system = *m_Impl->System;
		const JPH::RVec3 base = ToJolt(position);
		JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
		system.GetNarrowPhaseQueryNoLock().CollideShape(
			volume, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sRotationTranslation(ToJolt(*rotation), base),
			JPH::CollideShapeSettings(), base, collector, {}, LayerMaskFilter(filter.LayerMask), SeenBodies(filter));

		std::vector<UUID> entities;
		for (const JPH::CollideShapeResult& result : collector.mHits)
		{
			const JPH::BodyLockRead lock(system.GetBodyLockInterfaceNoLock(), result.mBodyID2);
			if (lock.Succeeded())
			{
				entities.emplace_back(lock.GetBody().GetUserData());
			}
		}
		std::ranges::sort(entities);
		entities.erase(std::ranges::unique(entities).begin(), entities.end());
		return entities;
	}
}
