#pragma once

#include "Gambit/Animation/Pose.h"
#include "Gambit/Asset/Asset.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Gambit
{
	struct SkeletonJoint
	{
		std::string Name;    // unique within the skeleton
		int32_t Parent = -1; // index of an earlier joint, -1 for roots
		JointPose Rest;      // the local transform of the file
		// Model space to joint space, of the first skin of the file that uses the joint; skinning uses the matrices of
		// the mesh it skins (MeshSkin), which may differ between skins.
		glm::mat4 InverseBind{ 1.0f };
	};

	// The joints of a skinned model (D-116): an asset, not entities. Joints are in an order in which a parent comes
	// before its children, so one pass computes model space.
	class Skeleton final : public Asset
	{
	public:
		static constexpr AssetType StaticType = AssetType::Skeleton;
		static constexpr size_t MaxJoints = 1024;

		// `joints` must be non-empty, at most MaxJoints, parents first, with distinct names; `rootMotionJoint` one of
		// them (all verified).
		explicit Skeleton(std::vector<SkeletonJoint> joints, uint32_t rootMotionJoint = 0);

		[[nodiscard]] AssetType GetType() const noexcept override { return StaticType; }

		[[nodiscard]] const std::vector<SkeletonJoint>& GetJoints() const noexcept { return m_Joints; }
		[[nodiscard]] size_t GetJointCount() const noexcept { return m_Joints.size(); }
		[[nodiscard]] std::optional<uint32_t> FindJoint(std::string_view name) const;
		[[nodiscard]] const std::vector<JointPose>& GetRestPose() const noexcept { return m_RestPose; }
		// The joint whose movement root motion reads unless an Animator names another: the first joint of a skin.
		[[nodiscard]] uint32_t GetRootMotionJoint() const noexcept { return m_RootMotionJoint; }

	private:
		std::vector<SkeletonJoint> m_Joints;
		std::vector<JointPose> m_RestPose;
		std::unordered_map<std::string_view, uint32_t> m_Lookup; // into m_Joints' names; lookups only
		uint32_t m_RootMotionJoint = 0;
	};

	// Local poses to model space (the space of the animator's entity): model[i] = model[parent] * local[i]. `locals`
	// and `model` hold one entry per joint of the skeleton.
	void ComputeModelMatrices(const Skeleton& skeleton, std::span<const JointPose> locals, std::span<glm::mat4> model);
}
