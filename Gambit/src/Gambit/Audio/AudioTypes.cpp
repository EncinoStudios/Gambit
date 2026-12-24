#include "gbpch.h"

#include "Gambit/Audio/AudioEvents.h"
#include "Gambit/Audio/AudioSettings.h"
#include "Gambit/Audio/Components/AudioComponents.h"
#include "Gambit/ECS/EventReflection.h"
#include "Gambit/Reflection/TypeRegistry.h"

#include <cmath>

namespace Gambit
{
	Result<void> ValidateAudioSettings(const AudioSettings& settings)
	{
		if (settings.MaxVoices < 1 || settings.MaxVoices > MaxAudioVoices)
		{
			return Error::Format("Audio.MaxVoices must be from 1 to {}, not {}", MaxAudioVoices, settings.MaxVoices);
		}
		const std::pair<std::string_view, float> volumes[] = {
			{ "MasterVolume", settings.MasterVolume }, { "MusicVolume", settings.MusicVolume },
			{ "SFXVolume", settings.SFXVolume },       { "VoiceVolume", settings.VoiceVolume },
			{ "UIVolume", settings.UIVolume },
		};
		for (const auto& [name, volume] : volumes)
		{
			if (!(volume >= 0.0f && volume <= MaxAudioVolume))
			{
				return Error::Format("Audio.{} must be from 0 to {}", name, MaxAudioVolume);
			}
		}
		if (!(settings.DopplerFactor >= 0.0f && settings.DopplerFactor <= 10.0f))
		{
			return Error("Audio.DopplerFactor must be from 0 to 10");
		}
		if (!(settings.SpeedOfSound >= 1.0f && settings.SpeedOfSound <= 1.0e6f))
		{
			return Error("Audio.SpeedOfSound must be from 1 to 1000000");
		}
		return {};
	}

	void RegisterAudioSettingsTypes(TypeRegistry& registry)
	{
		registry.RegisterStruct<AudioSettings>("AudioSettings")
			.Field("MaxVoices", &AudioSettings::MaxVoices, Attr::Range{ 1.0, MaxAudioVoices })
			.Field("MasterVolume", &AudioSettings::MasterVolume, Attr::Range{ 0.0, MaxAudioVolume })
			.Field("MusicVolume", &AudioSettings::MusicVolume, Attr::Range{ 0.0, MaxAudioVolume })
			.Field("SFXVolume", &AudioSettings::SFXVolume, Attr::Range{ 0.0, MaxAudioVolume })
			.Field("VoiceVolume", &AudioSettings::VoiceVolume, Attr::Range{ 0.0, MaxAudioVolume })
			.Field("UIVolume", &AudioSettings::UIVolume, Attr::Range{ 0.0, MaxAudioVolume })
			.Field("DopplerFactor", &AudioSettings::DopplerFactor, Attr::Range{ 0.0, 10.0 })
			.Field(
				"SpeedOfSound", &AudioSettings::SpeedOfSound, Attr::Range{ 1.0, 1.0e6 },
				Attr::Tooltip{ "World units per second" });
	}

	void RegisterAudioTypes(TypeRegistry& registry)
	{
		registry.RegisterEnum<AudioBus>("AudioBus")
			.Value("Master", AudioBus::Master)
			.Value("Music", AudioBus::Music)
			.Value("SFX", AudioBus::SFX)
			.Value("Voice", AudioBus::Voice)
			.Value("UI", AudioBus::UI);
		registry.RegisterEnum<AudioDistanceModel>("AudioDistanceModel")
			.Value("None", AudioDistanceModel::None)
			.Value("Inverse", AudioDistanceModel::Inverse)
			.Value("Linear", AudioDistanceModel::Linear)
			.Value("Exponential", AudioDistanceModel::Exponential);

		registry.RegisterComponent<AudioSourceComponent>("AudioSource")
			.Field("Clip", &AudioSourceComponent::Clip, Attr::AssetType{ "Audio" })
			.Field("Playing", &AudioSourceComponent::Playing)
			.Field("Time", &AudioSourceComponent::Time, Attr::Tooltip{ "Seconds within the clip" })
			.Field("Loop", &AudioSourceComponent::Loop)
			.Field("Volume", &AudioSourceComponent::Volume, Attr::Range{ 0.0, MaxAudioVolume })
			.Field("Pitch", &AudioSourceComponent::Pitch, Attr::Range{ 0.01, MaxAudioPitch })
			.Field("Bus", &AudioSourceComponent::Bus)
			.Field("Spatial", &AudioSourceComponent::Spatial)
			.Field("DistanceModel", &AudioSourceComponent::DistanceModel)
			.Field("MinDistance", &AudioSourceComponent::MinDistance, Attr::Range{ 0.001, MaxAudioDistance })
			.Field("MaxDistance", &AudioSourceComponent::MaxDistance, Attr::Range{ 0.001, MaxAudioDistance })
			.Field("Rolloff", &AudioSourceComponent::Rolloff, Attr::Range{ 0.0, 100.0 })
			.Field("Doppler", &AudioSourceComponent::Doppler, Attr::Range{ 0.0, 10.0 })
			.Field("Priority", &AudioSourceComponent::Priority, Attr::Range{ 0.0, 255.0 });
		registry.RegisterComponent<AudioListenerComponent>("AudioListener")
			.Field("Volume", &AudioListenerComponent::Volume, Attr::Range{ 0.0, MaxAudioVolume });

		registry.RegisterStruct<AudioFinishedEvent>("AudioFinished")
			.Field("Entity", &AudioFinishedEvent::Entity)
			.Field("Clip", &AudioFinishedEvent::Clip)
			.Field("Sound", &AudioFinishedEvent::Sound);
		RegisterWorldEvent<AudioFinishedEvent>(registry);
	}
}
