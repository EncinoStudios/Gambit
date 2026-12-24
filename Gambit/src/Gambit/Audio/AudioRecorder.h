#pragma once

#include "Gambit/Audio/AudioMixer.h"

#include <cstddef>
#include <vector>

namespace Gambit
{
	class World;

	struct AudioRecorderSettings
	{
		uint32_t SampleRate = 48000;
		uint32_t MaxVoices = 64;
		uint32_t SimulationHz = 60; // how many Captures make a second
	};

	// The levels of a stretch of a recording.
	struct AudioLevels
	{
		float Peak = 0.0f;     // the largest sample, 0..1
		double Loudness = 0.0; // root mean square in dBFS; SilentLoudness for silence
		uint64_t Limited = 0;  // frames that were too loud (the limiter turned them down)
	};

	inline constexpr double SilentLoudness = -120.0;

	// Listens to a simulation that no device plays (D-159): the mixer's output, pulled in step with the ticks, the
	// same on every run on a machine.
	class AudioRecorder
	{
	public:
		// The longest recording: beyond it Capture refuses.
		static constexpr uint32_t MaxSeconds = 600;

		[[nodiscard]] static Result<Scope<AudioRecorder>> Create(const AudioRecorderSettings& settings);

		// Adds the sound of the tick the world has just run. Fails after MaxSeconds.
		[[nodiscard]] Result<void> Capture(World& world);

		[[nodiscard]] const std::vector<float>& GetSamples() const noexcept { return m_Samples; } // interleaved
		[[nodiscard]] uint32_t GetSampleRate() const noexcept { return m_Settings.SampleRate; }
		[[nodiscard]] uint64_t GetFrameCount() const noexcept { return m_Samples.size() / AudioMixer::Channels; }
		[[nodiscard]] uint64_t GetVoicesStarted() const noexcept { return m_Mixer->GetStats().VoicesStarted; }
		// Of the whole recording and of each second of it (the last one may be shorter).
		[[nodiscard]] AudioLevels GetLevels() const;
		[[nodiscard]] const std::vector<AudioLevels>& GetSeconds() const noexcept { return m_Seconds; }
		// The recording as a WAV file of 16-bit stereo.
		[[nodiscard]] std::vector<std::byte> EncodeWav() const;

	private:
		AudioRecorder(const AudioRecorderSettings& settings, Scope<AudioMixer> mixer)
			: m_Settings(settings), m_Mixer(std::move(mixer))
		{}

		AudioRecorderSettings m_Settings;
		Scope<AudioMixer> m_Mixer;
		AudioScene m_Scene;
		uint64_t m_Ticks = 0;
		std::vector<float> m_Samples;
		std::vector<AudioLevels> m_Seconds;
		std::vector<double> m_SecondSquares; // sum of the squares of each second's samples
	};
}
