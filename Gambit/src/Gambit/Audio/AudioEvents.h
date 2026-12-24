#pragma once

#include "Gambit/Core/UUID.h"
#include "Gambit/ECS/EventQueue.h"

#include <cstdint>

namespace Gambit
{
	// A sound reached its end (D-157). Read it with world:Events("AudioFinished"). Looping sounds never do, and one
	// that is stopped does not.
	struct AudioFinishedEvent
	{
		UUID Entity; // of an AudioSource; null for a sound without an entity
		UUID Clip;
		uint32_t Sound = 0; // the Id of a sound without an entity (Audio.PlayOneShot); 0 for an AudioSource
	};

	inline void HashEvent(Hasher& hasher, const AudioFinishedEvent& event)
	{
		HashEventFields(hasher, event.Entity, event.Clip, event.Sound);
	}
}
