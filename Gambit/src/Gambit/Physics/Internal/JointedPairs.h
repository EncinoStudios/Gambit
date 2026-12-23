#pragma once

// Jolt.h comes before every other Jolt header.
#include <Jolt/Jolt.h>

#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>
#include <Jolt/Physics/Collision/GroupFilter.h>

#include <cstdint>
#include <map>
#include <utility>

namespace Gambit
{
	// The pairs of bodies, by index, that joints keep from colliding (D-108). Jolt asks it for every pair near each
	// other, from its job threads, before it looks at its contact cache; it changes only between steps, so neither the
	// threads nor contacts of earlier steps have a say in the answer.
	class JointedPairs final : public JPH::GroupFilter
	{
	public:
		// Called once per joint: a pair collides again when its last joint has let go.
		void Hold(uint32_t a, uint32_t b) { ++m_Joints[Key(a, b)]; }
		void LetGo(uint32_t a, uint32_t b)
		{
			const auto found = m_Joints.find(Key(a, b));
			if (--found->second == 0)
			{
				m_Joints.erase(found);
			}
		}
		[[nodiscard]] bool Holds(uint32_t a, uint32_t b) const { return m_Joints.contains(Key(a, b)); }

		// The group of a jointed body; bodies without joints need none.
		[[nodiscard]] JPH::CollisionGroup GroupOf(uint32_t body) const { return JPH::CollisionGroup(this, 0, body); }

		[[nodiscard]] bool CanCollide(const JPH::CollisionGroup& a, const JPH::CollisionGroup& b) const override
		{
			return !Holds(a.GetSubGroupID(), b.GetSubGroupID());
		}

	private:
		[[nodiscard]] static std::pair<uint32_t, uint32_t> Key(uint32_t a, uint32_t b) { return std::minmax(a, b); }

		std::map<std::pair<uint32_t, uint32_t>, uint32_t> m_Joints; // how many joints hold the pair
	};

	// What a character sees: everything it is not jointed to.
	class NotJointedFilter final : public JPH::BodyFilter
	{
	public:
		NotJointedFilter(const JointedPairs& pairs, JPH::BodyID body)
			: m_Pairs(pairs), m_Body(body)
		{}

		[[nodiscard]] bool ShouldCollide(const JPH::BodyID& other) const override
		{
			return !m_Pairs.Holds(m_Body.GetIndex(), other.GetIndex());
		}

	private:
		const JointedPairs& m_Pairs;
		JPH::BodyID m_Body;
	};
}
