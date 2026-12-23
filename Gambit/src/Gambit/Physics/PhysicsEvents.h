#pragma once

#include "Gambit/ECS/EventQueue.h"
#include "Gambit/Math/Math.h"

#include <cstdint>

// The world events of the physics module (D-102), per pair of body entities. Read them with world.Events<T>() (in Lua
// world:Events("CollisionEnter")).

namespace Gambit
{
	enum class ContactPhase : uint8_t
	{
		CollisionEnter,
		CollisionStay,
		CollisionExit,
		TriggerEnter,
		TriggerExit
	};

	// Collisions order the pair by UUID. Triggers put the sensor in EntityA. Exits carry no point, normal or impulse,
	// triggers no impulse. Normal points from EntityA to EntityB; Impulse estimates the newton seconds of this tick.
	template<ContactPhase Phase>
	struct ContactEvent
	{
		UUID EntityA;
		UUID EntityB;
		glm::vec3 Point{ 0.0f };
		glm::vec3 Normal{ 0.0f };
		float Impulse = 0.0f;
	};

	using CollisionEnterEvent = ContactEvent<ContactPhase::CollisionEnter>;
	using CollisionStayEvent = ContactEvent<ContactPhase::CollisionStay>;
	using CollisionExitEvent = ContactEvent<ContactPhase::CollisionExit>;
	using TriggerEnterEvent = ContactEvent<ContactPhase::TriggerEnter>;
	using TriggerExitEvent = ContactEvent<ContactPhase::TriggerExit>;

	template<ContactPhase Phase>
	void HashEvent(Hasher& hasher, const ContactEvent<Phase>& event)
	{
		HashEventFields(hasher, event.EntityA, event.EntityB, event.Point, event.Normal, event.Impulse);
	}

	struct JointBrokenEvent
	{
		UUID Entity; // the entity of the joint component
		UUID ConnectedEntity;
		float Force = 0.0f;  // newtons, when it broke
		float Torque = 0.0f; // newton metres
	};

	inline void HashEvent(Hasher& hasher, const JointBrokenEvent& event)
	{
		HashEventFields(hasher, event.Entity, event.ConnectedEntity, event.Force, event.Torque);
	}
}
