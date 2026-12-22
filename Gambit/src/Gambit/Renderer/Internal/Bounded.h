#pragma once

#include <algorithm>
#include <cmath>

namespace Gambit
{
	// A setting within its range. Scripts and files can hold anything, and NaN passes std::clamp.
	[[nodiscard]] inline float Bounded(float value, float low, float high, float fallback) noexcept
	{
		return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
	}
}
