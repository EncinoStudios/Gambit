#pragma once

#include "Gambit/Math/Math.h"

#include <span>
#include <vector>

namespace Gambit
{
	// The transform of a joint relative to its parent joint (to the animator's entity for root joints):
	// translation * rotation * scale.
	struct JointPose
	{
		glm::vec3 Translation{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		glm::vec3 Scale{ 1.0f };

		[[nodiscard]] glm::mat4 GetMatrix() const { return ComposeTransform(Translation, Rotation, Scale); }
		[[nodiscard]] bool operator==(const JointPose&) const = default;
	};
}
