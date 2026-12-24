#pragma once

#include "Gambit/Audio/AudioMixer.h"

#include <chrono>

namespace Gambit
{
	class World;

	// Where the sound of a running game goes.
	enum class AudioBackend : uint8_t
	{
		System, // the machine's sound device
		Null,   // a device that takes the samples at its rate and drops them (headless hosts, tests)
		None    // no sound at all (--no-audio): nothing is mixed
	};

	struct AudioOutputSettings
	{
		AudioBackend Backend = AudioBackend::System;
		uint32_t MaxVoices = 64;
		std::chrono::milliseconds Retry{ 2000 }; // how often a missing or lost device is looked for again
	};

	// Plays what a simulation plays on a device (D-158): what a host keeps next to the world it runs. The game goes on
	// the same without a device or when it is lost, and nothing of the device reaches the simulation.
	class AudioOutput
	{
	public:
		[[nodiscard]] static Result<Scope<AudioOutput>> Create(const AudioOutputSettings& settings);
		~AudioOutput();
		AudioOutput(const AudioOutput&) = delete;
		AudioOutput& operator=(const AudioOutput&) = delete;

		// Once a frame: the mixer follows the world; `paused` when the simulation is paused. Also looks for a lost
		// device.
		void Update(World& world, bool paused);
		// The player's own volume of a bus (see AudioMixer::SetPlayerVolume).
		void SetPlayerVolume(AudioBus bus, float volume);

		[[nodiscard]] bool HasDevice() const noexcept;
		// Null without sound (AudioBackend::None).
		[[nodiscard]] const AudioMixer* GetMixer() const noexcept;

		// For tests, with the Null backend: takes the device away as a pulled cable does, and keeps it from coming
		// back while `available` is false.
		void SetDeviceAvailable(bool available);

		struct State; // Internal

	private:
		explicit AudioOutput(Scope<State> state);

		Scope<State> m_State;
	};
}
