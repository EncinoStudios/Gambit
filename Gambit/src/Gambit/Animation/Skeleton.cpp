#include "gbpch.h"

#include "Gambit/Animation/Skeleton.h"

namespace Gambit
{
	Skeleton::Skeleton(std::vector<SkeletonJoint> joints, uint32_t rootMotionJoint)
		: m_Joints(std::move(joints)), m_RootMotionJoint(rootMotionJoint)
	{
		GB_CORE_VERIFY(
			!m_Joints.empty() && m_Joints.size() <= MaxJoints, "a skeleton has 1 to {} joints, not {}", MaxJoints,
			m_Joints.size());
		GB_CORE_VERIFY(m_RootMotionJoint < m_Joints.size(), "the root motion joint does not exist");
		m_RestPose.reserve(m_Joints.size());
		for (size_t index = 0; index < m_Joints.size(); ++index)
		{
			const SkeletonJoint& joint = m_Joints[index];
			GB_CORE_VERIFY(
				joint.Parent >= -1 && joint.Parent < static_cast<int32_t>(index), "joint {} comes before its parent {}",
				index, joint.Parent);
			const bool added = m_Lookup.emplace(joint.Name, static_cast<uint32_t>(index)).second;
			GB_CORE_VERIFY(added, "two joints are named '{}'", joint.Name);
			m_RestPose.push_back(joint.Rest);
		}
	}

	std::optional<uint32_t> Skeleton::FindJoint(std::string_view name) const
	{
		const auto found = m_Lookup.find(name);
		return found != m_Lookup.end() ? std::optional(found->second) : std::nullopt;
	}

	void ComputeModelMatrices(const Skeleton& skeleton, std::span<const JointPose> locals, std::span<glm::mat4> model)
	{
		const std::vector<SkeletonJoint>& joints = skeleton.GetJoints();
		GB_CORE_ASSERT(locals.size() == joints.size() && model.size() == joints.size(), "one entry per joint");
		for (size_t index = 0; index < joints.size(); ++index)
		{
			const glm::mat4 local = locals[index].GetMatrix();
			model[index] = joints[index].Parent >= 0 ? model[static_cast<size_t>(joints[index].Parent)] * local : local;
		}
	}
}
