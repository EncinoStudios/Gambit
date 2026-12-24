#pragma once

#include "Gambit/Core/UUID.h"

#include <cstdint>

// The components of sound (D-157): plain data (D-020); the AudioSystem advances the playback, the mixer follows it.

namespace Gambit
{
	class TypeRegistry;

	// The group a sound is mixed in (D-158); every bus plays into Master.
	enum class AudioBus : uint8_t
	{
		Master,
		Music,
		SFX,
		Voice,
		UI
	};

	inline constexpr size_t AudioBusCount = 5;

	// How a spatial sound gets quieter from MinDistance to MaxDistance; beyond them it stays as it is there.
	enum class AudioDistanceModel : uint8_t
	{
		None,       // the same everywhere
		Inverse,    // Min / (Min + Rolloff * (distance - Min))
		Linear,     // 1 - Rolloff * (distance - Min) / (Max - Min)
		Exponential // (distance / Min) ^ -Rolloff
	};

	// The limits of what a sound can be played with.
	inline constexpr float MaxAudioVolume = 16.0f;
	inline constexpr float MaxAudioPitch = 16.0f;
	inline constexpr float MaxAudioDistance = 1.0e6f;

	// A sound that an entity plays. Playing, Time and the settings are simulation state: Time advances with the tick.
	struct AudioSourceComponent
	{
		UUID Clip; // an Audio asset
		bool Playing = true;
		double Time = 0.0; // seconds within the clip
		bool Loop = false;
		float Volume = 1.0f; // linear
		float Pitch = 1.0f;  // how fast Time runs, above 0
		AudioBus Bus = AudioBus::SFX;
		bool Spatial = true; // heard from the entity's place; false: the same everywhere
		AudioDistanceModel DistanceModel = AudioDistanceModel::Inverse;
		float MinDistance = 1.0f;
		float MaxDistance = 100.0f;
		float Rolloff = 1.0f;
		float Doppler = 1.0f;   // how much movement changes the pitch; 0: not at all
		int32_t Priority = 128; // higher is kept when more sounds play than the mixer has voices
	};

	// Where the world is heard from; without an active one, the primary camera.
	struct AudioListenerComponent
	{
		float Volume = 1.0f; // of everything heard here
	};

	// Registers the audio components, their enums and the AudioFinished event.
	void RegisterAudioTypes(TypeRegistry& registry);
}
