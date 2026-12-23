#pragma once

#include "Gambit/Core/UUID.h"
#include "Gambit/ECS/EventQueue.h"

#include <string>

namespace Gambit
{
	// A clip's time passed over one of its events (D-118). Read with world.Events<AnimationEvent>() (in Lua
	// world:Events("AnimationEvent")).
	struct AnimationEvent
	{
		UUID Entity; // the entity with the Animator
		std::string Layer;
		UUID Clip;
		std::string Name;
		double Time = 0.0;   // the event's time in the clip
		float Weight = 1.0f; // of its layer, times its share of a crossfade
	};

	// A tween that runs once arrived at its target. In Lua world:Events("TweenFinished").
	struct TweenFinishedEvent
	{
		UUID Entity;
		std::string Field;
	};

	inline void HashEvent(Hasher& hasher, const TweenFinishedEvent& event)
	{
		HashEventFields(hasher, event.Entity, event.Field);
	}

	inline void HashEvent(Hasher& hasher, const AnimationEvent& event)
	{
		HashEventFields(hasher, event.Entity, event.Layer, event.Clip, event.Name, event.Time, event.Weight);
	}
}
