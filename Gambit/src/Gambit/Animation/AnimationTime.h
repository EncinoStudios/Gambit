#pragma once

#include "Gambit/Animation/AnimationClip.h"

#include <cstdint>
#include <span>
#include <vector>

// How clip time moves and which events it passes (D-118): times are seconds within the clip, wrapped by subtraction.

namespace Gambit
{
	// The most events one layer emits in one tick.
	inline constexpr size_t MaxEventsPerAdvance = 1000;

	struct ClipAdvance
	{
		double From = 0.0; // where the movement started, within [0, duration]
		double Time = 0.0; // where it ended
		// How often a looping clip was left at its end (positive) or at its start (negative) on the way.
		int64_t Passes = 0;
		bool Overflow = false; // events beyond MaxEventsPerAdvance were dropped
	};

	// Moves `time` by `delta` seconds (negative: backwards) and appends to `passed` the events (sorted by time, within
	// [0, duration]) that the movement passes over, in the order it passes them: each one exactly once per pass, the
	// end of a pass before the start of the next. An event at the starting point counts only with `includeStart`, for
	// a clip that starts playing. A clip that does not loop stops at its ends. Numbers that are not finite move
	// nothing.
	[[nodiscard]] ClipAdvance AdvanceClipTime(
		double duration, std::span<const AnimationMarker> events, double time, double delta, bool loop,
		bool includeStart, std::vector<const AnimationMarker*>& passed);
}
