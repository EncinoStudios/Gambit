#include "gbpch.h"

#include "Gambit/Audio/AudioSpatial.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Gambit
{
	namespace
	{
		constexpr float NoDirection = 1.0e-4f;
	}

	float ComputeDistanceGain(const AudioDistance& distance, float to) noexcept
	{
		const float min = std::max(distance.Min, 1.0e-3f);
		const float max = std::max(distance.Max, min);
		const float at = std::isfinite(to) ? std::clamp(to, min, max) : max;
		const float rolloff = std::max(distance.Rolloff, 0.0f);
		float gain = 1.0f;
		switch (distance.Model)
		{
			case AudioDistanceModel::None:
				break;
			case AudioDistanceModel::Inverse:
				gain = min / (min + rolloff * (at - min));
				break;
			case AudioDistanceModel::Linear:
				gain = max > min ? 1.0f - rolloff * (at - min) / (max - min) : 1.0f;
				break;
			case AudioDistanceModel::Exponential:
				gain = std::pow(at / min, -rolloff);
				break;
		}
		return std::isfinite(gain) ? std::clamp(gain, 0.0f, 1.0f) : 0.0f;
	}

	AudioPan ComputePan(const AudioListenerPose& listener, const glm::vec3& position) noexcept
	{
		const glm::vec3 offset = position - listener.Position;
		const float length = glm::length(offset);
		float side = 0.0f;
		if (std::isfinite(length) && length > NoDirection)
		{
			side = std::clamp(glm::dot(offset / length, listener.Right), -1.0f, 1.0f);
		}
		const float angle = (side + 1.0f) * std::numbers::pi_v<float> / 4.0f;
		return { std::cos(angle), std::sin(angle) };
	}

	float ComputeDopplerPitch(
		const AudioListenerPose& listener, const glm::vec3& position, const glm::vec3& velocity, float factor,
		float speedOfSound) noexcept
	{
		const glm::vec3 offset = position - listener.Position;
		const float length = glm::length(offset);
		if (!(factor > 0.0f) || !(speedOfSound > 0.0f) || !std::isfinite(length) || length <= NoDirection)
		{
			return 1.0f;
		}
		const glm::vec3 toSource = offset / length;
		// Speeds towards each other raise the pitch. Far below the speed of sound on both sides of the fraction.
		const float limit = 0.5f * speedOfSound;
		const float listenerSpeed = std::clamp(glm::dot(listener.Velocity, toSource) * factor, -limit, limit);
		const float sourceSpeed = std::clamp(glm::dot(velocity, -toSource) * factor, -limit, limit);
		const float pitch = (speedOfSound + listenerSpeed) / (speedOfSound - sourceSpeed);
		return std::isfinite(pitch) ? std::clamp(pitch, 0.5f, 2.0f) : 1.0f;
	}
}
