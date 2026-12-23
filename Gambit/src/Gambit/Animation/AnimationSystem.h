#pragma once

#include "Gambit/Core/Result.h"

namespace Gambit
{
	class AssetManager;
	class World;

	struct AnimationSetup
	{
		AssetManager* Assets = nullptr; // where clips and skeletons come from; must outlive the world
	};

	// Gives a simulation world what animates it (D-117, D-119): the TweenSystem (PrePhysics), the AnimationSystem
	// (Animation phase, also in edit mode) and the BoneAttachmentSystem (Transform phase, before the TransformSystem).
	// Call it after World::BeginSimulation and before scripts add their systems.
	[[nodiscard]] Result<void> AttachAnimation(World& world, const AnimationSetup& setup);
}
