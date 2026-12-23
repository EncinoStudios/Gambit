#pragma once

// Jolt.h comes before every other Jolt header.
#include <Jolt/Jolt.h>

#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>

namespace Gambit
{
	// The broad phase as queries and characters see it: it reports the bodies whose own bounds are hit, by index.
	// Jolt's reports them in the order of its trees and finds more than there is, because the boxes in a tree are as
	// large as the way that a body went since the tree was built. Both can decide where a character goes (the first
	// body that it is stuck in pushes it out), and the trees of a copied world are not those of the original (D-101).
	class ExactBroadPhase final : public JPH::BroadPhaseQuery
	{
	public:
		ExactBroadPhase(const JPH::BroadPhaseQuery& trees, const JPH::BodyLockInterfaceNoLock& bodies)
			: m_Trees(trees), m_Bodies(bodies)
		{}

		void CastRay(
			const JPH::RayCast& ray, JPH::RayCastBodyCollector& collector, const JPH::BroadPhaseLayerFilter& broadPhase,
			const JPH::ObjectLayerFilter& layers) const override;
		void CollideAABox(
			const JPH::AABox& box, JPH::CollideShapeBodyCollector& collector,
			const JPH::BroadPhaseLayerFilter& broadPhase, const JPH::ObjectLayerFilter& layers) const override;
		void CastAABox(
			const JPH::AABoxCast& cast, JPH::CastShapeBodyCollector& collector,
			const JPH::BroadPhaseLayerFilter& broadPhase, const JPH::ObjectLayerFilter& layers) const override;

		// Neither characters nor the queries of PhysicsWorld ask these.
		void CollideSphere(
			JPH::Vec3Arg center, float radius, JPH::CollideShapeBodyCollector& collector,
			const JPH::BroadPhaseLayerFilter& broadPhase, const JPH::ObjectLayerFilter& layers) const override
		{
			m_Trees.CollideSphere(center, radius, collector, broadPhase, layers);
		}
		void CollidePoint(
			JPH::Vec3Arg point, JPH::CollideShapeBodyCollector& collector, const JPH::BroadPhaseLayerFilter& broadPhase,
			const JPH::ObjectLayerFilter& layers) const override
		{
			m_Trees.CollidePoint(point, collector, broadPhase, layers);
		}
		void CollideOrientedBox(
			const JPH::OrientedBox& box, JPH::CollideShapeBodyCollector& collector,
			const JPH::BroadPhaseLayerFilter& broadPhase, const JPH::ObjectLayerFilter& layers) const override
		{
			m_Trees.CollideOrientedBox(box, collector, broadPhase, layers);
		}
		[[nodiscard]] JPH::AABox GetBounds() const override { return m_Trees.GetBounds(); }

	private:
		template<typename Hit, typename Collector, typename Refine>
		void Report(std::vector<Hit>& hits, Collector& collector, const Refine& refine) const;

		const JPH::BroadPhaseQuery& m_Trees;
		const JPH::BodyLockInterfaceNoLock& m_Bodies;
	};
}
