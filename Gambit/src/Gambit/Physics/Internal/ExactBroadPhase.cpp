#include "gbpch.h"

#include "Gambit/Physics/Internal/ExactBroadPhase.h"

#include <Jolt/Geometry/RayAABox.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Collision/AABoxCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>

#include <algorithm>
#include <vector>

namespace Gambit
{
	namespace
	{
		// Keeps every hit. Jolt's collector of that name needs a complete hit type wherever its header is included.
		template<typename Collector, typename Hit>
		class AllHits final : public Collector
		{
		public:
			void AddHit(const Hit& hit) override { Hits.push_back(hit); }

			std::vector<Hit> Hits;
		};

		[[nodiscard]] const JPH::BodyID& IdOf(const JPH::BodyID& hit)
		{
			return hit;
		}
		[[nodiscard]] const JPH::BodyID& IdOf(const JPH::BroadPhaseCastResult& hit)
		{
			return hit.mBodyID;
		}
	}

	// `refine` decides with the bounds of a body whether it is hit, and corrects the hit.
	template<typename Hit, typename Collector, typename Refine>
	void ExactBroadPhase::Report(std::vector<Hit>& hits, Collector& collector, const Refine& refine) const
	{
		std::ranges::sort(hits, {}, [](const Hit& hit) { return IdOf(hit).GetIndex(); });
		for (Hit& hit : hits)
		{
			if (collector.ShouldEarlyOut())
			{
				return;
			}
			const JPH::Body* body = m_Bodies.TryGetBody(IdOf(hit));
			if (body != nullptr && refine(body->GetWorldSpaceBounds(), hit))
			{
				collector.AddHit(hit);
			}
		}
	}

	void ExactBroadPhase::CastRay(
		const JPH::RayCast& ray, JPH::RayCastBodyCollector& collector, const JPH::BroadPhaseLayerFilter& broadPhase,
		const JPH::ObjectLayerFilter& layers) const
	{
		AllHits<JPH::RayCastBodyCollector, JPH::BroadPhaseCastResult> all;
		all.ResetEarlyOutFraction(collector.GetEarlyOutFraction());
		m_Trees.CastRay(ray, all, broadPhase, layers);
		const JPH::RayInvDirection inverse(ray.mDirection);
		Report(all.Hits, collector, [&](const JPH::AABox& bounds, JPH::BroadPhaseCastResult& hit) {
			hit.mFraction = JPH::RayAABox(ray.mOrigin, inverse, bounds.mMin, bounds.mMax);
			return hit.mFraction < collector.GetEarlyOutFraction();
		});
	}

	void ExactBroadPhase::CollideAABox(
		const JPH::AABox& box, JPH::CollideShapeBodyCollector& collector, const JPH::BroadPhaseLayerFilter& broadPhase,
		const JPH::ObjectLayerFilter& layers) const
	{
		AllHits<JPH::CollideShapeBodyCollector, JPH::BodyID> all;
		m_Trees.CollideAABox(box, all, broadPhase, layers);
		Report(all.Hits, collector, [&](const JPH::AABox& bounds, const JPH::BodyID&) { return bounds.Overlaps(box); });
	}

	void ExactBroadPhase::CastAABox(
		const JPH::AABoxCast& cast, JPH::CastShapeBodyCollector& collector,
		const JPH::BroadPhaseLayerFilter& broadPhase, const JPH::ObjectLayerFilter& layers) const
	{
		AllHits<JPH::CastShapeBodyCollector, JPH::BroadPhaseCastResult> all;
		all.ResetEarlyOutFraction(collector.GetEarlyOutFraction());
		m_Trees.CastAABox(cast, all, broadPhase, layers);
		const JPH::Vec3 origin = cast.mBox.GetCenter();
		const JPH::Vec3 extent = cast.mBox.GetExtent();
		const JPH::RayInvDirection inverse(cast.mDirection);
		Report(all.Hits, collector, [&](const JPH::AABox& bounds, JPH::BroadPhaseCastResult& hit) {
			hit.mFraction = JPH::RayAABox(origin, inverse, bounds.mMin - extent, bounds.mMax + extent);
			return hit.mFraction < collector.GetPositiveEarlyOutFraction();
		});
	}
}
