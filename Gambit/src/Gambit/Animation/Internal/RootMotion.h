#pragma once

#include "Gambit/Animation/AnimationClip.h"
#include "Gambit/Animation/AnimationTime.h"
#include "Gambit/Animation/PoseMath.h"
#include "Gambit/Animation/Skeleton.h"

#include <optional>
#include <span>

namespace Gambit::Internal
{
	// A movement over the ground: a turn about +Y, then a shift, in the space of the animator's entity.
	struct RootStep
	{
		glm::vec3 Translation{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
	};

	// `amount` of the way from `step` to `other`.
	void Blend(RootStep& step, const RootStep& other, float amount);

	// Root motion (D-120) is what the root motion joint does over the ground: its horizontal position and its turn
	// about the vertical, measured in the animator's space against its rest pose. Height and tilt stay in the pose.
	// The joints above it count with their rest pose.
	class RootMotion
	{
	public:
		// Nullopt when a parent of the joint has no size in the rest pose.
		[[nodiscard]] static std::optional<RootMotion> Make(const Skeleton& skeleton, uint32_t joint);

		[[nodiscard]] uint32_t GetJoint() const noexcept { return m_Joint; }
		// Takes the movement out of a sampled pose: the joint stays above its rest position, facing as it does there.
		void Remove(PoseSample& sample) const;
		// What the clip moved over the span that AdvanceClipTime covered.
		[[nodiscard]] RootStep
		Measure(const AnimationClip& clip, std::span<const JointBinding> bindings, const ClipAdvance& advanced) const;

	private:
		// Where the movement is at a moment: M with M * (pose without movement) = pose of the clip.
		[[nodiscard]] RootStep At(const AnimationTrack& track, double time) const;
		// The position and orientation of the joint in animator space for a local pose.
		void ToModel(
			const glm::vec3& translation, const glm::quat& rotation, glm::vec3& position, glm::quat& orientation) const;
		[[nodiscard]] glm::quat YawOf(const glm::quat& orientation) const;

		uint32_t m_Joint = 0;
		glm::mat4 m_Parent{ 1.0f };
		glm::mat4 m_InverseParent{ 1.0f };
		glm::quat m_ParentRotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		JointPose m_Rest;
		glm::vec3 m_RestPosition{ 0.0f };
		glm::quat m_RestOrientation{ 1.0f, 0.0f, 0.0f, 0.0f };
	};
}
