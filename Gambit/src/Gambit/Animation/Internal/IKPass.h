#pragma once

namespace Gambit
{
	class AnimationWorld;
	class World;
}

namespace Gambit::Internal
{
	// Applies the IK components of every active animator to its Pose (D-139), an animator whose targets hang on another
	// one after that one. Part of the Animation phase, after the clips and overrides.
	void SolveIK(World& world, AnimationWorld& animation);
}
