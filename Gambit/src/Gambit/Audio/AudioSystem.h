#pragma once

#include "Gambit/Audio/AudioSettings.h"
#include "Gambit/Core/Result.h"

namespace Gambit
{
	class AssetManager;
	class World;

	struct AudioSetup
	{
		AudioSettings Settings;
		AssetManager* Assets = nullptr; // where clips come from; must outlive the world
	};

	// Gives a simulation world what plays its sounds (D-157): the AudioWorld and the AudioSystem, which runs after the
	// transforms of the tick. No device: a mixer follows the world from outside (AudioMixer). Call it like
	// AttachPhysics.
	[[nodiscard]] Result<void> AttachAudio(World& world, const AudioSetup& setup);
}
