#include "gbpch.h"

#include "Gambit/Audio/AudioOutput.h"

#include "Gambit/ECS/World.h"

#include <miniaudio.h>

#include <atomic>

namespace Gambit
{
	struct AudioOutput::State
	{
		AudioOutputSettings Settings;
		Scope<AudioMixer> Mixer;
		AudioScene Scene;

		ma_context Context{};
		bool ContextReady = false;
		ma_device Device{};
		bool DeviceReady = false;
		std::atomic<bool> Lost{ false }; // set by the device's threads
		bool Available = true;           // false: tests keep the device away
		std::chrono::steady_clock::time_point NextTry{};

		~State()
		{
			// The device before the mixer it reads.
			CloseDevice();
			if (ContextReady)
			{
				ma_context_uninit(&Context);
			}
		}

		static void OnData(ma_device* device, void* output, const void* /*input*/, ma_uint32 frames)
		{
			static_cast<State*>(device->pUserData)->Mixer->Render(static_cast<float*>(output), frames);
		}

		static void OnNotification(const ma_device_notification* notification)
		{
			if (notification->type == ma_device_notification_type_stopped)
			{
				static_cast<State*>(notification->pDevice->pUserData)->Lost.store(true);
			}
		}

		// Opens and starts the device; `rate` 0 takes the device's own.
		bool OpenDevice(uint32_t rate)
		{
			if (!Available || !ContextReady)
			{
				return false;
			}
			ma_device_config config = ma_device_config_init(ma_device_type_playback);
			config.playback.format = ma_format_f32;
			config.playback.channels = AudioMixer::Channels;
			config.sampleRate = rate;
			config.dataCallback = &State::OnData;
			config.notificationCallback = &State::OnNotification;
			config.pUserData = this;
			if (ma_device_init(&Context, &config, &Device) != MA_SUCCESS)
			{
				return false;
			}
			DeviceReady = true;
			return true;
		}

		bool StartDevice()
		{
			Lost.store(false);
			if (ma_device_start(&Device) != MA_SUCCESS)
			{
				CloseDevice();
				return false;
			}
			return true;
		}

		void CloseDevice()
		{
			if (DeviceReady)
			{
				ma_device_uninit(&Device); // waits for the callbacks
				DeviceReady = false;
			}
		}

		void Maintain()
		{
			if (DeviceReady && !Lost.load())
			{
				return;
			}
			if (DeviceReady)
			{
				GB_CORE_WARN("audio: the sound device is gone; the game goes on without it");
				CloseDevice();
				NextTry = std::chrono::steady_clock::now() + Settings.Retry;
				return;
			}
			const auto now = std::chrono::steady_clock::now();
			if (now < NextTry)
			{
				return;
			}
			NextTry = now + Settings.Retry;
			if (OpenDevice(Mixer->GetSampleRate()) && StartDevice())
			{
				GB_CORE_INFO("audio: a sound device is there again");
			}
		}
	};

	Result<Scope<AudioOutput>> AudioOutput::Create(const AudioOutputSettings& settings)
	{
		Scope<State> state = CreateScope<State>();
		state->Settings = settings;
		if (settings.Backend == AudioBackend::None)
		{
			return Scope<AudioOutput>(new AudioOutput(std::move(state)));
		}

		// miniaudio's own list ends with its null backend, which would pass for a sound device.
		constexpr ma_backend System[] = { ma_backend_wasapi,     ma_backend_dsound, ma_backend_coreaudio,
			                              ma_backend_pulseaudio, ma_backend_alsa,   ma_backend_jack };
		constexpr ma_backend Silent[] = { ma_backend_null };
		const bool null = settings.Backend == AudioBackend::Null;
		const ma_backend* backends = null ? Silent : System;
		const auto count = static_cast<ma_uint32>(null ? std::size(Silent) : std::size(System));
		state->ContextReady = ma_context_init(backends, count, nullptr, &state->Context) == MA_SUCCESS;

		AudioMixerSettings mixer;
		mixer.MaxVoices = settings.MaxVoices;
		mixer.StreamThread = true;
		const bool opened = state->OpenDevice(0);
		if (opened && state->Device.sampleRate >= 8000 && state->Device.sampleRate <= 384000)
		{
			mixer.SampleRate = state->Device.sampleRate;
		}
		else
		{
			state->CloseDevice(); // open it again at the mixer's rate
		}
		Result<Scope<AudioMixer>> created = AudioMixer::Create(mixer);
		if (!created)
		{
			return created.GetError();
		}
		state->Mixer = std::move(*created);
		if (!(state->DeviceReady ? state->StartDevice() : state->OpenDevice(mixer.SampleRate) && state->StartDevice()))
		{
			GB_CORE_WARN("audio: there is no sound device; the game goes on without one");
			state->NextTry = std::chrono::steady_clock::now() + settings.Retry;
		}
		return Scope<AudioOutput>(new AudioOutput(std::move(state)));
	}

	AudioOutput::AudioOutput(Scope<State> state)
		: m_State(std::move(state))
	{}

	AudioOutput::~AudioOutput() = default;

	void AudioOutput::Update(World& world, bool paused)
	{
		State& state = *m_State;
		if (state.Mixer == nullptr)
		{
			return;
		}
		ExtractAudioScene(world, state.Scene);
		state.Scene.Paused = paused;
		state.Mixer->Update(state.Scene);
		state.Maintain();
	}

	void AudioOutput::SetPlayerVolume(AudioBus bus, float volume)
	{
		if (m_State->Mixer != nullptr)
		{
			m_State->Mixer->SetPlayerVolume(bus, volume);
		}
	}

	bool AudioOutput::HasDevice() const noexcept
	{
		return m_State->DeviceReady && !m_State->Lost.load();
	}

	const AudioMixer* AudioOutput::GetMixer() const noexcept
	{
		return m_State->Mixer.get();
	}

	void AudioOutput::SetDeviceAvailable(bool available)
	{
		State& state = *m_State;
		state.Available = available;
		if (!available && state.DeviceReady)
		{
			ma_device_stop(&state.Device); // what a lost device does: the stopped notification
		}
	}
}
