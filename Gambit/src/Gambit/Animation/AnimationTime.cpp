#include "gbpch.h"

#include "Gambit/Animation/AnimationTime.h"

#include <algorithm>
#include <cmath>

namespace Gambit
{
	namespace
	{
		// Sums of time steps land a hair beside the times of a file.
		constexpr double Tolerance = 1e-6;
		// Passes are counted in a 64-bit integer; no clip is meant to be passed more often in one tick.
		constexpr double MaxPasses = 1e12;
	}

	ClipAdvance AdvanceClipTime(
		double duration, std::span<const AnimationMarker> events, double time, double delta, bool loop,
		bool includeStart, std::vector<const AnimationMarker*>& passed)
	{
		ClipAdvance result;
		time = std::isfinite(time) ? time : 0.0;
		delta = std::isfinite(delta) ? delta : 0.0;
		const size_t first = passed.size();
		const auto add = [&](const AnimationMarker& event) {
			if (passed.size() - first < MaxEventsPerAdvance)
			{
				passed.push_back(&event);
			}
			else
			{
				result.Overflow = true;
			}
		};
		if (!(duration > 0.0))
		{
			for (const AnimationMarker& event : events)
			{
				if (includeStart)
				{
					add(event);
				}
			}
			return result;
		}

		double from = loop ? time - std::floor(time / duration) * duration : std::clamp(time, 0.0, duration);
		if (loop && !(from < duration))
		{
			from = 0.0;
		}
		const bool forward = delta >= 0.0;
		if (loop && !forward && includeStart && from <= Tolerance)
		{
			from = duration; // a loop that starts backwards does so at its end, not at the start of the next pass
		}
		double to = from + delta;
		to = loop ? std::clamp(to, -MaxPasses * duration, MaxPasses * duration) : std::clamp(to, 0.0, duration);

		// Positions are pass * duration + event time, on an unrolled time line.
		const auto visit = [&](int64_t pass, const AnimationMarker& event) {
			const double position = static_cast<double>(pass) * duration + event.Time;
			const bool moved = forward ? position > from + Tolerance && position <= to + Tolerance
									   : position < from - Tolerance && position >= to - Tolerance;
			const bool start = includeStart && pass == 0 && std::abs(event.Time - from) <= Tolerance;
			if (moved || start)
			{
				add(event);
			}
		};
		if (!events.empty())
		{
			int64_t low = 0;
			int64_t high = 0;
			if (loop)
			{
				low = static_cast<int64_t>(std::floor(std::min(from, to) / duration)) - 1;
				high = static_cast<int64_t>(std::floor(std::max(from, to) / duration)) + 1;
				// Passes beyond the cap would only be counted as dropped.
				constexpr auto Cap = static_cast<int64_t>(MaxEventsPerAdvance) + 3;
				if (high - low > Cap)
				{
					result.Overflow = true;
					(forward ? high : low) = forward ? low + Cap : high - Cap;
				}
			}
			const int64_t passes = high - low + 1;
			for (int64_t step = 0; step < passes; ++step)
			{
				const int64_t pass = forward ? low + step : high - step;
				for (size_t index = 0; index < events.size(); ++index)
				{
					visit(pass, events[forward ? index : events.size() - 1 - index]);
				}
			}
		}

		result.From = from;
		if (loop)
		{
			double passes = std::floor(to / duration);
			double wrapped = to - passes * duration;
			if (duration - wrapped < Tolerance)
			{
				wrapped = 0.0;
				passes += 1.0;
			}
			result.Time = std::max(wrapped, 0.0);
			result.Passes = static_cast<int64_t>(passes);
		}
		else
		{
			result.Time = to;
		}
		return result;
	}
}
