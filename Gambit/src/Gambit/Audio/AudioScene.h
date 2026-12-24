#pragma once

#include "Gambit/Audio/AudioClip.h"
#include "Gambit/Audio/AudioSpatial.h"
#include "Gambit/Audio/Components/AudioComponents.h"
#include "Gambit/Core/UUID.h"

#include <array>
#include <compare>
#include <vector>

namespace Gambit
{
	class World;

	// Names a sound from one extraction to the next: the entity of an AudioSource, or a sound without an entity.
	struct AudioItemKey
	{
		UUID Entity;
		uint32_t Sound = 0;

		auto operator<=>(const AudioItemKey&) const = default;
	};

	// One sound that plays.
	struct AudioItem
	{
		AudioItemKey Key;
		uint32_t Serial = 0;       // another one when it jumped
		Ref<const AudioData> Clip; // never null
		double Time = 0.0;         // seconds within the clip
		bool Loop = false;
		float Pitch = 1.0f;   // how fast Time runs
		float Doppler = 1.0f; // what movement multiplies the pitch heard by; Time does not know of it
		float Gain = 1.0f;    // linear: volume and fade, not the clip's, the distance's or the bus's
		AudioBus Bus = AudioBus::SFX;
		bool Spatial = false;
		glm::vec3 Position{ 0.0f };
		AudioDistance Distance;
		int32_t Priority = 128;
	};

	// What a mixer needs of a simulation (D-158): a copy, so that the mixer never reads the world.
	struct AudioScene
	{
		std::vector<AudioItem> Items;
		AudioListenerPose Listener;
		std::array<float, AudioBusCount> BusVolumes{ 1.0f, 1.0f, 1.0f, 1.0f, 1.0f }; // of the project and scripts
		bool Paused = false;                                                         // the simulation is paused
	};

	// Fills `scene` with what plays in `world` as of its last tick; empty for a world without audio.
	void ExtractAudioScene(World& world, AudioScene& scene);
}
