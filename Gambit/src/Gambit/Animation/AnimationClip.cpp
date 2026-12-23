#include "gbpch.h"

#include "Gambit/Animation/AnimationClip.h"

#include "Gambit/Math/DMath.h"

#include <array>

namespace Gambit
{
	namespace
	{
		glm::quat ToQuat(const float* values)
		{
			return glm::quat(values[3], values[0], values[1], values[2]); // w, x, y, z
		}
	}

	Result<void> AnimationCurve::Validate() const
	{
		if (Width == 0 || Times.empty())
		{
			return Error("a curve needs at least one key");
		}
		const size_t perKey = size_t{ Width } * (Mode == Interpolation::CubicSpline ? 3 : 1);
		if (Values.size() != Times.size() * perKey)
		{
			return Error::Format("{} keys need {} values, not {}", Times.size(), Times.size() * perKey, Values.size());
		}
		for (size_t index = 0; index < Times.size(); ++index)
		{
			if (!std::isfinite(Times[index]) || Times[index] < 0.0f)
			{
				return Error("a key time is negative or not finite");
			}
			if (index > 0 && !(Times[index] > Times[index - 1]))
			{
				return Error("key times are not strictly increasing");
			}
		}
		if (!std::ranges::all_of(Values, [](float value) { return std::isfinite(value); }))
		{
			return Error("a key value is not finite");
		}
		return {};
	}

	void AnimationCurve::Sample(double time, std::span<float> out) const
	{
		GB_CORE_ASSERT(out.size() == Width, "one number per component");
		const bool cubic = Mode == Interpolation::CubicSpline;
		const size_t stride = size_t{ Width } * (cubic ? 3 : 1);
		const size_t valueOffset = cubic ? Width : 0;
		// The first key after `time`.
		const auto after = std::ranges::upper_bound(
			Times, time, std::ranges::less{}, [](float key) { return static_cast<double>(key); });
		const auto next = static_cast<size_t>(after - Times.begin());
		if (next == 0 || next == Times.size() || Mode == Interpolation::Step)
		{
			const size_t key = next == 0 ? 0 : next - 1;
			std::copy_n(Values.begin() + static_cast<std::ptrdiff_t>(key * stride + valueOffset), Width, out.begin());
			return;
		}
		const size_t previous = next - 1;
		const double length = static_cast<double>(Times[next]) - static_cast<double>(Times[previous]);
		const auto s = static_cast<float>((time - static_cast<double>(Times[previous])) / length);
		const float* from = Values.data() + previous * stride;
		const float* to = Values.data() + next * stride;
		if (!cubic)
		{
			for (uint32_t i = 0; i < Width; ++i)
			{
				out[i] = from[i] + (to[i] - from[i]) * s;
			}
			return;
		}
		const auto td = static_cast<float>(length);
		const float s2 = s * s;
		const float s3 = s2 * s;
		for (uint32_t i = 0; i < Width; ++i)
		{
			const float v0 = from[Width + i];
			const float b0 = from[2 * Width + i]; // out-tangent of the previous key
			const float a1 = to[i];               // in-tangent of the next key
			const float v1 = to[Width + i];
			out[i] = (2.0f * s3 - 3.0f * s2 + 1.0f) * v0 + (s3 - 2.0f * s2 + s) * td * b0
				+ (-2.0f * s3 + 3.0f * s2) * v1 + (s3 - s2) * td * a1;
		}
	}

	glm::quat AnimationCurve::SampleRotation(double time) const
	{
		GB_CORE_ASSERT(Width == 4, "a rotation has four numbers");
		if (Mode == Interpolation::Linear)
		{
			const auto after = std::ranges::upper_bound(
				Times, time, std::ranges::less{}, [](float key) { return static_cast<double>(key); });
			const auto next = static_cast<size_t>(after - Times.begin());
			if (next > 0 && next < Times.size())
			{
				const size_t previous = next - 1;
				const double length = static_cast<double>(Times[next]) - static_cast<double>(Times[previous]);
				const auto s = static_cast<float>((time - static_cast<double>(Times[previous])) / length);
				return DMath::Slerp(
					DMath::Normalize(ToQuat(Values.data() + previous * 4)),
					DMath::Normalize(ToQuat(Values.data() + next * 4)), s);
			}
		}
		std::array<float, 4> value{};
		Sample(time, value);
		return DMath::Normalize(ToQuat(value.data()));
	}

	AnimationClip::AnimationClip(
		std::string name, std::vector<AnimationTrack> tracks, std::vector<AnimationMarker> events,
		std::vector<std::string> problems)
		: m_Name(std::move(name)),
		  m_Tracks(std::move(tracks)),
		  m_Events(std::move(events)),
		  m_Problems(std::move(problems))
	{
		for (const AnimationTrack& track : m_Tracks)
		{
			for (const std::optional<AnimationCurve>* curve :
			     { &track.Translation, &track.Rotation, &track.Scale, &track.Weights })
			{
				if (!curve->has_value())
				{
					continue;
				}
				const Result<void> valid = (*curve)->Validate();
				GB_CORE_VERIFY(valid.HasValue(), "invalid curve: {}", valid.GetError().Message);
				m_Duration = std::max(m_Duration, static_cast<double>((*curve)->Times.back()));
			}
		}
		for (AnimationMarker& event : m_Events)
		{
			event.Time = std::clamp(event.Time, 0.0, m_Duration);
		}
		std::ranges::stable_sort(m_Events, {}, &AnimationMarker::Time);
	}
}
