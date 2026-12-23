#include "gbpch.h"

#include "Gambit/Animation/Internal/RootMotion.h"

#include "Gambit/Math/DMath.h"

#include <algorithm>
#include <cmath>

namespace Gambit::Internal
{
	namespace
	{
		// More passes of a clip in one tick than this are cut off.
		constexpr int64_t MaxPasses = 100;
		const glm::quat Identity{ 1.0f, 0.0f, 0.0f, 0.0f };

		RootStep Then(const RootStep& first, const RootStep& second)
		{
			return { first.Translation + first.Rotation * second.Translation,
				     DMath::Normalize(first.Rotation * second.Rotation) };
		}

		// The movement from `a` to `b`, seen from `a`.
		RootStep Between(const RootStep& a, const RootStep& b)
		{
			const glm::quat back = glm::conjugate(a.Rotation);
			return { back * (b.Translation - a.Translation), DMath::Normalize(back * b.Rotation) };
		}
	}

	void Blend(RootStep& step, const RootStep& other, float shift, float turn)
	{
		if (shift >= 1.0f)
		{
			step.Translation = other.Translation;
		}
		else if (shift > 0.0f)
		{
			step.Translation += (other.Translation - step.Translation) * shift;
		}
		if (turn >= 1.0f)
		{
			step.Rotation = other.Rotation;
		}
		else if (turn > 0.0f)
		{
			step.Rotation = DMath::Slerp(step.Rotation, other.Rotation, turn);
		}
	}

	std::optional<RootMotion> RootMotion::Make(const Skeleton& skeleton, uint32_t joint)
	{
		RootMotion motion;
		motion.m_Joint = joint;
		std::vector<glm::mat4> model(skeleton.GetJointCount());
		ComputeModelMatrices(skeleton, skeleton.GetRestPose(), model);
		motion.m_Rest = skeleton.GetRestPose()[joint];
		if (const int32_t parent = skeleton.GetJoints()[joint].Parent; parent >= 0)
		{
			motion.m_Parent = model[static_cast<size_t>(parent)];
			glm::vec3 translation;
			glm::vec3 scale;
			if (!DecomposeTransform(motion.m_Parent, translation, motion.m_ParentRotation, scale))
			{
				return std::nullopt;
			}
			motion.m_InverseParent = glm::inverse(motion.m_Parent);
		}
		motion.ToModel(
			motion.m_Rest.Translation, motion.m_Rest.Rotation, motion.m_RestPosition, motion.m_RestOrientation);
		return motion;
	}

	void RootMotion::ToModel(
		const glm::vec3& translation, const glm::quat& rotation, glm::vec3& position, glm::quat& orientation) const
	{
		position = glm::vec3(m_Parent * glm::vec4(translation, 1.0f));
		orientation = DMath::Normalize(m_ParentRotation * rotation);
	}

	glm::quat RootMotion::YawOf(const glm::quat& orientation) const
	{
		// The twist about +Y of the turn from the rest orientation.
		const glm::quat turn = orientation * glm::conjugate(m_RestOrientation);
		const float length = std::sqrt(turn.w * turn.w + turn.y * turn.y);
		if (!(length > 1e-6f))
		{
			return Identity;
		}
		const float sign = turn.w < 0.0f ? -1.0f : 1.0f;
		return { sign * turn.w / length, 0.0f, sign * turn.y / length, 0.0f };
	}

	void RootMotion::Remove(PoseSample& sample) const
	{
		JointPose& value = sample.Values[m_Joint];
		const JointCoverage& coverage = sample.Coverage[m_Joint];
		if (coverage.Rotation > 0.0f)
		{
			const glm::quat orientation = DMath::Normalize(m_ParentRotation * value.Rotation);
			value.Rotation =
				DMath::Normalize(glm::conjugate(m_ParentRotation) * (glm::conjugate(YawOf(orientation)) * orientation));
		}
		if (coverage.Translation > 0.0f)
		{
			glm::vec3 position = glm::vec3(m_Parent * glm::vec4(value.Translation, 1.0f));
			position.x = m_RestPosition.x;
			position.z = m_RestPosition.z;
			value.Translation = glm::vec3(m_InverseParent * glm::vec4(position, 1.0f));
		}
	}

	RootStep RootMotion::At(const AnimationTrack& track, double time) const
	{
		glm::vec3 translation = m_Rest.Translation;
		glm::quat rotation = m_Rest.Rotation;
		if (track.Translation)
		{
			track.Translation->Sample(time, std::span<float>(&translation.x, 3));
		}
		if (track.Rotation)
		{
			rotation = track.Rotation->SampleRotation(time);
		}
		glm::vec3 position;
		glm::quat orientation;
		ToModel(translation, rotation, position, orientation);
		const glm::quat yaw = track.Rotation ? YawOf(orientation) : Identity;
		// The turn is about the joint: the shift makes up for the turned rest position.
		glm::vec3 shift =
			(track.Translation ? position : m_RestPosition) - yaw * glm::vec3(m_RestPosition.x, 0.0f, m_RestPosition.z);
		shift.y = 0.0f;
		return { shift, yaw };
	}

	RootStep Crossfade(const RootMovement& from, const RootMovement& to, float fraction)
	{
		RootStep step = from.Step;
		Blend(
			step, to.Step, CrossfadeShare(from.Translation, to.Translation, fraction),
			CrossfadeShare(from.Rotation, to.Rotation, fraction));
		return step;
	}

	RootMovement RootMotion::Measure(
		const AnimationClip& clip, std::span<const JointBinding> bindings, const ClipAdvance& advanced) const
	{
		const auto binding = std::ranges::find(bindings, m_Joint, &JointBinding::Joint);
		if (binding == bindings.end())
		{
			return {};
		}
		const AnimationTrack& track = clip.GetTracks()[binding->Track];
		const float shift = track.Translation ? 1.0f : 0.0f;
		const float turn = track.Rotation ? 1.0f : 0.0f;
		const auto span = [&](double from, double to) { return Between(At(track, from), At(track, to)); };
		if (advanced.Passes == 0)
		{
			return { span(advanced.From, advanced.Time), shift, turn };
		}
		const double duration = clip.GetDuration();
		const bool forward = advanced.Passes > 0;
		const double leave = forward ? duration : 0.0;
		const double enter = forward ? 0.0 : duration;
		RootStep step = span(advanced.From, leave);
		const int64_t whole = std::min(std::abs(advanced.Passes) - 1, MaxPasses);
		if (whole > 0)
		{
			const RootStep pass = span(enter, leave);
			for (int64_t index = 0; index < whole; ++index)
			{
				step = Then(step, pass);
			}
		}
		return { Then(step, span(enter, advanced.Time)), shift, turn };
	}
}
