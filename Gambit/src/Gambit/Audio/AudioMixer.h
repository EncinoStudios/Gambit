#pragma once

#include "Gambit/Audio/AudioScene.h"
#include "Gambit/Audio/AudioSettings.h"
#include "Gambit/Core/Result.h"

#include <cstdint>

namespace Gambit
{
	struct AudioMixerSettings
	{
		uint32_t SampleRate = 48000; // of the output; 8000..384000
		uint32_t MaxVoices = 64;     // 1..MaxAudioVoices
		// Streamed clips are decoded ahead by a thread of the mixer. Off: Render decodes them itself, which makes it
		// give the same samples every time and is only for pulled rendering (D-159, D-162).
		bool StreamThread = false;
	};

	struct AudioMixerStats
	{
		uint32_t Voices = 0;        // sounds with a voice, as of the last Update
		uint32_t Silenced = 0;      // sounds without one, because MaxVoices others matter more
		uint64_t VoicesStarted = 0; // since the mixer was made
		uint64_t LimitedFrames = 0; // output frames that were too loud and that the limiter turned down
	};

	// Makes the sound of a simulation (D-158): stereo frames of an AudioScene. Update is called by the game's thread,
	// Render by the one thread that wants the samples (a device's or the game's). Render takes no lock, allocates
	// nothing and never waits for Update.
	class AudioMixer
	{
	public:
		static constexpr uint32_t Channels = 2;
		static constexpr float LimiterCeiling = 0.98f;
		static constexpr float RampSeconds = 0.005f; // of every change of volume, and of starts and stops

		[[nodiscard]] static Result<Scope<AudioMixer>> Create(const AudioMixerSettings& settings);
		~AudioMixer();
		AudioMixer(const AudioMixer&) = delete;
		AudioMixer& operator=(const AudioMixer&) = delete;

		// Takes over what plays now: starts, moves, changes and ends voices.
		void Update(const AudioScene& scene);
		// The next `frames` frames, interleaved left and right.
		void Render(float* output, uint32_t frames);

		// The player's own volume of a bus, multiplied on top of the game's; scripts cannot see it (D-158).
		void SetPlayerVolume(AudioBus bus, float volume);
		[[nodiscard]] uint32_t GetSampleRate() const noexcept;
		[[nodiscard]] AudioMixerStats GetStats() const noexcept;

		struct State; // Internal

	private:
		explicit AudioMixer(Scope<State> state);

		Scope<State> m_State;
	};
}
