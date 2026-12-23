#pragma once

// Jolt.h comes before every other Jolt header.
#include <Jolt/Jolt.h>

#include "Gambit/Math/Math.h"

namespace Gambit
{
	[[nodiscard]] inline JPH::Vec3 ToJolt(const glm::vec3& value)
	{
		return JPH::Vec3(value.x, value.y, value.z);
	}

	[[nodiscard]] inline JPH::Quat ToJolt(const glm::quat& value)
	{
		return JPH::Quat(value.x, value.y, value.z, value.w);
	}

	[[nodiscard]] inline glm::vec3 ToGlm(JPH::Vec3Arg value)
	{
		return { value.GetX(), value.GetY(), value.GetZ() };
	}

	[[nodiscard]] inline glm::quat ToGlm(JPH::QuatArg value)
	{
		return glm::quat(value.GetW(), value.GetX(), value.GetY(), value.GetZ());
	}
}
