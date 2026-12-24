#pragma once

#include "Gambit/Animation/Pose.h"
#include "Gambit/Math/Math.h"

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

// The solvers of inverse kinematics (D-139): pure functions on a path of joints, deterministic (D-011: DMath and
// exactly rounded arithmetic only). Positions, targets and poles are points in the space of `IKChain::Base`'s parent
// (for a skeleton: the space of the animator's entity). Solvers change joint rotations only, so lengths never change;
// the solved rotations depend on the arguments alone and never on an earlier solve.

namespace Gambit
{
	// A path of joints, each the child of the one before.
	struct IKChain
	{
		glm::mat4 Base{ 1.0f };        // the model matrix of the first joint's parent
		std::vector<JointPose> Joints; // local to the parent
	};

	// The model matrix of every joint of the chain.
	[[nodiscard]] std::vector<glm::mat4> ComputeChainMatrices(const IKChain& chain);

	struct TwoBoneGoal
	{
		size_t Mid = 1; // index of the middle joint (the knee); the first joint is the root, the last one the end
		glm::vec3 Target{ 0.0f };
		std::optional<glm::vec3> Pole; // the middle joint bends towards this point
		float Softness = 0.0f;         // 0..1 of the full length: from there on the limb approaches straight gently
	};

	// Analytic IK of two bones. Without a pole (or with one on the line to the target) the middle joint keeps the side
	// it bends to; a straight limb takes it from `rest` (the rest pose of the same joints). A target out of reach is
	// approached as far as the limb goes. Scales inside the limb are fine; only very uneven ones (about 1 to 1.5 and
	// more) can have it bend in a jump. Returns false (chain unchanged) when a bone has no length or no size.
	[[nodiscard]] bool SolveTwoBoneIK(IKChain& chain, const IKChain& rest, const TwoBoneGoal& goal);

	// What a joint of a FABRIK chain may do, against its rest rotation. A hinge wins over a cone.
	struct IKJointLimit
	{
		size_t Joint = 0;                     // index in the chain (not the last one, which does not rotate)
		std::optional<float> Cone{};          // radians the bone may leave its rest direction by
		std::optional<glm::vec3> HingeAxis{}; // in the joint's own space: it turns about this axis only
		float MinAngle = 0.0f;                // of a hinge, radians from the rest rotation
		float MaxAngle = 0.0f;
	};

	struct ChainGoal
	{
		glm::vec3 Target{ 0.0f };
		int Iterations = 10;
		float Tolerance = 0.001f; // stops when the last joint is this close
		std::vector<IKJointLimit> Limits;
	};

	// FABRIK from the first joint of the chain to its last. It counts on bones that keep their length: with scales that
	// are not uniform on joints inside the chain (above it they do no harm) it only gets near the target. A limited
	// joint stays within its limit, also when the pose given does not; limits can keep the chain from a target that it
	// could reach another way around, and have it change sides in a jump. Returns false (chain unchanged) when the
	// chain has no length.
	[[nodiscard]] bool SolveChainIK(IKChain& chain, const IKChain& rest, const ChainGoal& goal);

	struct LookAtGoal
	{
		glm::vec3 Target{ 0.0f };
		glm::vec3 Forward{ 0.0f, 0.0f, 1.0f }; // of the last joint, in its own space
		glm::vec3 Up{ 0.0f, 1.0f, 0.0f };      // likewise; keeps the roll of the pose
		float MaxAngle = 1.5707964f;           // radians from where the pose looks; behind it turns back (D-147)
		std::vector<float> Shares;             // one per joint of the chain: its part of the turn
	};

	// Turns the joints so that Forward of the last one points at the target. Each joint with a share takes that part of
	// what is left of the turn, so the last one with a share completes it. Returns false (chain unchanged) when no
	// joint has a share or the axes have no length.
	[[nodiscard]] bool SolveLookAt(IKChain& chain, const LookAtGoal& goal);

	// Turns the joint so that its world rotation (as decomposing `world * model` gives it) is `rotation`; `world` is
	// the linear part of the space the chain is in. Nothing changes where no rotation does that (a scale of 0).
	void SetJointWorldRotation(IKChain& chain, size_t joint, const glm::mat3& world, const glm::quat& rotation);

	// The rotations of `solved` moved back towards those of `original`: weight 1 keeps them, 0 restores.
	void BlendRotations(std::span<JointPose> solved, std::span<const JointPose> original, float weight);
}
