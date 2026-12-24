#pragma once

#include "Gambit/Core/Result.h"

#include <cstdint>

namespace Gambit
{
	class TypeRegistry;

	// The most voices a project can ask the mixer for.
	inline constexpr uint32_t MaxAudioVoices = 256;

	// The "Audio" part of the project settings (D-158).
	struct AudioSettings
	{
		uint32_t MaxVoices = 64; // sounds mixed at once; the others go on silently
		// The bus volumes a simulation starts with; scripts change them.
		float MasterVolume = 1.0f;
		float MusicVolume = 1.0f;
		float SFXVolume = 1.0f;
		float VoiceVolume = 1.0f;
		float UIVolume = 1.0f;
		float DopplerFactor = 1.0f;  // scales the Doppler effect of every sound; 0 turns it off
		float SpeedOfSound = 343.0f; // world units per second
	};

	[[nodiscard]] Result<void> ValidateAudioSettings(const AudioSettings& settings);

	// Registers the struct "AudioSettings".
	void RegisterAudioSettingsTypes(TypeRegistry& registry);
}
