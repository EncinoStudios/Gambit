#pragma once

#include "Gambit/Audio/Components/AudioComponents.h"
#include "Gambit/Math/Math.h"

// The formulas of how a spatial sound is heard (D-158). Presentation: nothing of the simulation depends on them.

namespace Gambit
{
	struct AudioDistance
	{
		AudioDistanceModel Model = AudioDistanceModel::Inverse;
		float Min = 1.0f;
		float Max = 100.0f;
		float Rolloff = 1.0f;
	};

	// Where the world is heard from.
	struct AudioListenerPose
	{
		glm::vec3 Position{ 0.0f };
		glm::vec3 Right{ 1.0f, 0.0f, 0.0f };
		glm::vec3 Velocity{ 0.0f };
		float Volume = 1.0f;
	};

	// The gain of a sound at `distance` (see AudioDistanceModel), 0..1.
	[[nodiscard]] float ComputeDistanceGain(const AudioDistance& distance, float to) noexcept;

	struct AudioPan
	{
		float Left = 1.0f;
		float Right = 1.0f;
	};

	// Equal power panning of a mono sound towards the side of `position` the listener has it on; what has no direction
	// (at the listener) is in the middle. Left^2 + Right^2 is 1.
	[[nodiscard]] AudioPan ComputePan(const AudioListenerPose& listener, const glm::vec3& position) noexcept;

	// The factor that the movement of source and listener along the line between them changes the pitch by, within
	// [0.5, 2].
	[[nodiscard]] float ComputeDopplerPitch(
		const AudioListenerPose& listener, const glm::vec3& position, const glm::vec3& velocity, float factor,
		float speedOfSound) noexcept;
}
