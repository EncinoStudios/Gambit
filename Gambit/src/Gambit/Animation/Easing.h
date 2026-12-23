#pragma once

#include "Gambit/Animation/Components/AnimationComponents.h"

#include <optional>
#include <span>
#include <string_view>

// The easing curves of tweens (Robert Penner's), deterministic (D-011).

namespace Gambit
{
	// Every easing, in the order of the enum.
	[[nodiscard]] std::span<const TweenEasing> GetTweenEasings() noexcept;
	// "Linear", "QuadIn", ...
	[[nodiscard]] std::string_view ToString(TweenEasing easing) noexcept;
	[[nodiscard]] std::optional<TweenEasing> ParseTweenEasing(std::string_view name) noexcept;

	// The curve at `t`: exactly 0 up to 0 and exactly 1 from 1 on. Back and Elastic leave [0, 1] in between.
	[[nodiscard]] double Ease(TweenEasing easing, double t) noexcept;
}
