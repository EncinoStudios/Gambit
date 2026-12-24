#include "gbpch.h"

#include "Gambit/Audio/AudioSystem.h"

#include "Gambit/Audio/AudioWorld.h"
#include "Gambit/ECS/World.h"

namespace Gambit
{
	namespace
	{
		class AudioSystem final : public ISystem
		{
		public:
			[[nodiscard]] std::string_view GetName() const override { return "Audio"; }
			// After the transforms: sounds are where their entities are at the end of the tick.
			[[nodiscard]] SystemPhase GetPhase() const override { return SystemPhase::PreRender; }

			void OnUpdate(World& world, TimeStep timeStep) override
			{
				if (AudioWorld* audio = AudioWorld::Find(world); audio != nullptr)
				{
					audio->Advance(world, static_cast<double>(timeStep.GetSeconds()));
				}
			}
		};
	}

	Result<void> AttachAudio(World& world, const AudioSetup& setup)
	{
		if (AudioWorld::Find(world) == nullptr)
		{
			world.SetResource(CreateScope<AudioWorld>(setup.Assets, setup.Settings));
		}
		return world.GetScheduler().AddSystem(CreateScope<AudioSystem>());
	}
}
