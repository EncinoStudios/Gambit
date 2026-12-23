#include "gbpch.h"

#include <Jolt/Jolt.h>

#include "Gambit/ECS/World.h"
#include "Gambit/Physics/Internal/JoltConversions.h"
#include "Gambit/Physics/Internal/PhysicsWorldImpl.h"

#include <Jolt/Physics/Collision/EstimateCollisionResponse.h>

#include <bit>
#include <tuple>

// Contacts between sub-shapes become events between entities (D-102).

namespace Gambit
{
	void ContactCollector::Record(
		const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold,
		const JPH::ContactSettings& settings)
	{
		ContactRecord record;
		record.A = body1.GetUserData();
		record.B = body2.GetUserData();
		record.SubShapeA = manifold.mSubShapeID1.GetValue();
		record.SubShapeB = manifold.mSubShapeID2.GetValue();
		record.Depth = manifold.mPenetrationDepth;
		record.Normal = ToGlm(manifold.mWorldSpaceNormal);
		const JPH::uint count = static_cast<JPH::uint>(manifold.mRelativeContactPointsOn1.size());
		if (count > 0)
		{
			JPH::Vec3 sum = JPH::Vec3::sZero();
			for (JPH::uint i = 0; i < count; ++i)
			{
				sum += manifold.mRelativeContactPointsOn1[i];
			}
			record.Point = ToGlm(JPH::Vec3(manifold.mBaseOffset) + sum / static_cast<float>(count));
		}
		if (body1.IsSensor() || body2.IsSensor())
		{
			record.Sensor = body1.IsSensor() ? record.A : record.B;
			if (body1.IsSensor() && body2.IsSensor())
			{
				record.Sensor = std::min(record.A, record.B);
			}
		}
		else
		{
			// Reads velocities only, which no job changes while contacts are found.
			JPH::CollisionEstimationResult estimate;
			JPH::EstimateCollisionResponse(
				body1, body2, manifold, estimate, settings.mCombinedFriction, settings.mCombinedRestitution);
			for (const float impulse : estimate.mContactImpulse)
			{
				record.Impulse += impulse;
			}
		}
		if (record.B < record.A)
		{
			std::swap(record.A, record.B);
			std::swap(record.SubShapeA, record.SubShapeB);
			record.Normal = -record.Normal;
		}
		const std::scoped_lock lock(m_Mutex);
		m_Records.push_back(record);
	}

	std::vector<ContactRecord> ContactCollector::Take()
	{
		std::vector<ContactRecord> records;
		{
			const std::scoped_lock lock(m_Mutex);
			records.swap(m_Records);
		}
		// A total order by content: the order of the job threads must leave no trace, not even in sums of floats.
		const auto key = [](const ContactRecord& r) {
			return std::tuple(
				r.A, r.B, r.SubShapeA, r.SubShapeB, std::bit_cast<uint32_t>(r.Depth),
				std::bit_cast<uint32_t>(r.Point.x), std::bit_cast<uint32_t>(r.Point.y),
				std::bit_cast<uint32_t>(r.Point.z), std::bit_cast<uint32_t>(r.Impulse),
				std::bit_cast<uint32_t>(r.Normal.x), std::bit_cast<uint32_t>(r.Normal.y),
				std::bit_cast<uint32_t>(r.Normal.z));
		};
		std::ranges::sort(records, [&key](const ContactRecord& a, const ContactRecord& b) { return key(a) < key(b); });
		return records;
	}

	void PhysicsWorld::Impl::EmitContacts(World& world)
	{
		struct Contact
		{
			UUID Sensor;
			const ContactRecord* Deepest = nullptr;
			float Impulse = 0.0f;
		};
		const std::vector<ContactRecord> records = Listener.Take();
		std::map<PairKey, Contact> reported;
		for (const ContactRecord& record : records)
		{
			const PairKey key{ UUID(record.A), UUID(record.B) };
			Contact& contact = reported[key];
			contact.Impulse += record.Impulse;
			if (contact.Deepest == nullptr || record.Depth > contact.Deepest->Depth)
			{
				contact.Deepest = &record;
			}
			if (record.Sensor != 0)
			{
				contact.Sensor = UUID(record.Sensor);
			}
		}

		// Jolt reports nothing for pairs that sleep: they still touch.
		std::map<PairKey, TouchState> touching;
		for (const auto& [key, contact] : reported)
		{
			touching.emplace(key, TouchState{ contact.Sensor });
		}
		const JPH::BodyLockInterface& locks = System->GetBodyLockInterfaceNoLock();
		for (const auto& [key, state] : Touching)
		{
			if (touching.contains(key))
			{
				continue;
			}
			const JPH::BodyID first = FindBody(key.first);
			const JPH::BodyID second = FindBody(key.second);
			const JPH::Body* a = first.IsInvalid() ? nullptr : locks.TryGetBody(first);
			const JPH::Body* b = second.IsInvalid() ? nullptr : locks.TryGetBody(second);
			if (a == nullptr || b == nullptr || a->IsActive() || b->IsActive())
			{
				continue;
			}
			// Both sleep or stand: they touch on, if they could be found touching at all.
			const bool collides = PairFilter.ShouldCollide(a->GetObjectLayer(), b->GetObjectLayer())
				&& !Jointed->Holds(first.GetIndex(), second.GetIndex());
			const bool detected = a->IsDynamic() || b->IsDynamic() || (a->IsKinematic() && b->IsSensor())
				|| (b->IsKinematic() && a->IsSensor());
			const bool sameKind = (a->IsSensor() || b->IsSensor()) == state.Sensor.IsValid();
			if (collides && detected && sameKind)
			{
				touching.emplace(key, state);
			}
		}

		// Triggers put the sensor first.
		const auto order = [](const PairKey& key, UUID sensor) {
			return sensor == key.second ? std::pair(key.second, key.first) : std::pair(key.first, key.second);
		};
		for (const auto& [key, state] : Touching)
		{
			const auto now = touching.find(key);
			if (now != touching.end() && now->second.Sensor.IsValid() == state.Sensor.IsValid())
			{
				continue;
			}
			const auto [a, b] = order(key, state.Sensor);
			if (state.Sensor.IsValid())
			{
				world.Events<TriggerExitEvent>().Emplace(a, b);
			}
			else
			{
				world.Events<CollisionExitEvent>().Emplace(a, b);
			}
		}
		for (const auto& [key, contact] : reported)
		{
			const auto before = Touching.find(key);
			const bool entered =
				before == Touching.end() || before->second.Sensor.IsValid() != contact.Sensor.IsValid();
			const auto [a, b] = order(key, contact.Sensor);
			const glm::vec3 normal = a == key.first ? contact.Deepest->Normal : -contact.Deepest->Normal;
			const glm::vec3 point = contact.Deepest->Point;
			if (contact.Sensor.IsValid())
			{
				if (entered)
				{
					world.Events<TriggerEnterEvent>().Emplace(a, b, point, normal, 0.0f);
				}
			}
			else if (entered)
			{
				world.Events<CollisionEnterEvent>().Emplace(a, b, point, normal, contact.Impulse);
			}
			else
			{
				world.Events<CollisionStayEvent>().Emplace(a, b, point, normal, contact.Impulse);
			}
		}
		Touching = std::move(touching);
	}
}
