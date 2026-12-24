#include "gbpch.h"

#include "Gambit/Audio/AudioScene.h"

#include "Gambit/Audio/AudioWorld.h"
#include "Gambit/ECS/Components/CoreComponents.h"
#include "Gambit/ECS/World.h"

namespace Gambit
{
	void ExtractAudioScene(World& world, AudioScene& scene)
	{
		scene.Items.clear();
		scene.Listener = {};
		scene.BusVolumes = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
		AudioWorld* audio = AudioWorld::Find(world);
		if (audio == nullptr)
		{
			return;
		}
		const AudioSettings& settings = audio->GetSettings();
		scene.Listener = audio->GetListener();
		for (size_t bus = 0; bus < AudioBusCount; ++bus)
		{
			scene.BusVolumes[bus] = audio->GetBusVolume(static_cast<AudioBus>(bus));
		}

		const auto add = [&](AudioItem item, const glm::vec3& velocity, float doppler) {
			if (item.Spatial)
			{
				item.Doppler = ComputeDopplerPitch(
					scene.Listener, item.Position, velocity, doppler * settings.DopplerFactor, settings.SpeedOfSound);
			}
			scene.Items.push_back(std::move(item));
		};

		entt::registry& registry = world.GetRegistry();
		for (const auto&& [handle, id, source] : world.View<const IDComponent, const AudioSourceComponent>().each())
		{
			const AudioSourceState* state = audio->FindSourceState(id.ID);
			if (!source.Playing || state == nullptr || !state->Running)
			{
				continue;
			}
			AudioItem item;
			item.Clip = audio->FindClip(source.Clip);
			if (item.Clip == nullptr || !(source.Pitch > 0.0f))
			{
				continue;
			}
			item.Key.Entity = id.ID;
			item.Serial = state->Serial;
			item.Time = source.Time;
			item.Loop = source.Loop;
			item.Pitch = std::min(source.Pitch, MaxAudioPitch);
			item.Gain = std::clamp(source.Volume, 0.0f, MaxAudioVolume) * state->Fade.Get();
			item.Bus = source.Bus;
			// A source without a place is heard the same everywhere.
			const auto* transform = registry.try_get<WorldTransformComponent>(handle);
			item.Spatial = source.Spatial && transform != nullptr;
			item.Position = transform != nullptr ? glm::vec3(transform->Matrix[3]) : glm::vec3(0.0f);
			item.Distance = { source.DistanceModel, source.MinDistance, source.MaxDistance, source.Rolloff };
			item.Priority = source.Priority;
			add(std::move(item), state->Velocity, source.Doppler);
		}

		for (const AudioSound& sound : audio->GetSounds())
		{
			if (sound.Paused)
			{
				continue;
			}
			AudioItem item;
			item.Clip = audio->FindClip(sound.Clip);
			if (item.Clip == nullptr)
			{
				continue;
			}
			item.Key.Sound = sound.Id;
			item.Serial = sound.Serial;
			item.Time = sound.Time;
			item.Loop = sound.Loop;
			item.Pitch = sound.Pitch;
			item.Gain = sound.Volume.Get() * sound.Fade.Get();
			item.Bus = sound.Bus;
			item.Spatial = sound.Spatial;
			item.Position = sound.Position;
			item.Distance = sound.Distance;
			item.Priority = sound.Priority;
			add(std::move(item), sound.Velocity, 1.0f);
		}
	}
}
