#pragma once

#include "Audio/AudioTestSupport.h"
#include "ECS/TestWorld.h"
#include "TestUtils/TempDirectory.h"

#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Audio/AudioEvents.h"
#include "Gambit/Audio/AudioSystem.h"
#include "Gambit/Audio/AudioWorld.h"
#include "Gambit/ECS/Components/CoreComponents.h"
#include "Gambit/ECS/Systems/TransformSystem.h"

#include <string>
#include <vector>

namespace Gambit::Tests
{
	// A simulation world with audio over a project of generated clips. Ticks are 1/64 s, which doubles hold exactly.
	struct AudioWorldFixture
	{
		static constexpr float Step = 1.0f / 64.0f;
		static constexpr uint32_t Rate = 6400; // 100 frames to a tick

		TempDirectory Directory;
		TestWorld Types;
		AssetManager Assets{ Directory.GetVFSRef(), { "Assets" }, Types.Registry };
		World& Scene = *Types.Scene;

		AudioWorldFixture() { Attach(Scene); }

		void Attach(World& world, const AudioSettings& settings = {})
		{
			REQUIRE(world.GetScheduler().AddSystem(CreateScope<TransformSystem>()));
			AudioSetup setup;
			setup.Settings = settings;
			setup.Assets = &Assets;
			REQUIRE(AttachAudio(world, setup));
		}

		// Writes a clip of `frames` frames of a constant value, or of the samples given.
		AssetHandle AddClip(
			const std::string& name, const std::vector<float>& samples, const Json& settings = Json::object(),
			uint32_t channels = 1, uint32_t rate = Rate)
		{
			WriteClip(name, samples, channels, rate);
			Assets.Scan();
			const AssetHandle handle = Assets.GetHandle("Assets/" + name);
			REQUIRE(handle.IsValid());
			if (!settings.empty())
			{
				REQUIRE(Assets.SetImportSettings(handle, settings));
			}
			return handle;
		}

		AssetHandle AddClip(const std::string& name, size_t frames, float value = 0.5f)
		{
			return AddClip(name, std::vector<float>(frames, value));
		}

		void WriteClip(
			const std::string& name, const std::vector<float>& samples, uint32_t channels = 1, uint32_t rate = Rate)
		{
			const std::vector<std::byte> file = MakeWav(samples, rate, channels);
			Directory.WriteFile(
				"Assets/" + name, std::string_view(reinterpret_cast<const char*>(file.data()), file.size()));
		}

		Entity AddSource(AssetHandle clip, const std::string& name = "Source", World* world = nullptr)
		{
			Entity entity = (world != nullptr ? *world : Scene).CreateEntity(name);
			AudioSourceComponent source;
			source.Clip = clip;
			entity.AddComponent<AudioSourceComponent>(source);
			if (!entity.HasComponent<TransformComponent>())
			{
				entity.AddComponent<TransformComponent>();
			}
			return entity;
		}

		void Tick(int count = 1, World* world = nullptr)
		{
			for (int i = 0; i < count; ++i)
			{
				(world != nullptr ? *world : Scene).Tick(TimeStep(Step));
			}
		}

		[[nodiscard]] AudioWorld& Audio() { return *AudioWorld::Find(Scene); }

		// The events of the last tick (those of the current buffer).
		[[nodiscard]] std::vector<AudioFinishedEvent> Finished()
		{
			const auto events = Scene.Events<AudioFinishedEvent>().ViewCurrent();
			return { events.begin(), events.end() };
		}
	};
}
