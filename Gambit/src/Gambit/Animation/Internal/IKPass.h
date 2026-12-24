#pragma once

namespace Gambit
{
	class AnimationWorld;
	class World;
}

namespace Gambit::Internal
{
	// What changes the poses of the active animators relative to what clips and overrides give (part of the Animation
	// phase, after these): first, with `offsets`, the overrides that are offsets (D-146), then the IK components
	// (D-139), an animator whose targets hang on another one after that one.
	void CorrectPoses(World& world, AnimationWorld& animation, bool offsets);
}
