#pragma once

#include "Gambit/Animation/AnimationClip.h"
#include "Gambit/Animation/Components/AnimationComponents.h"
#include "Gambit/Animation/Pose.h"
#include "Gambit/Animation/Skeleton.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

// Sampling and blending of poses (D-116 to D-118): pure functions on plain data, deterministic (D-011). Rotations are
// blended along the shorter arc, so q and -q in a clip give the same result.

namespace Gambit
{
	// How much of a joint's translation, rotation and scale a sample has: 0 where the clip says nothing.
	struct JointCoverage
	{
		float Translation = 0.0f;
		float Rotation = 0.0f;
		float Scale = 0.0f;

		[[nodiscard]] bool operator==(const JointCoverage&) const = default;
	};

	// What a clip says about the morph weights of one target of a pose: all of them, or nothing.
	struct MorphSample
	{
		std::vector<float> Weights;
		float Coverage = 0.0f;

		[[nodiscard]] bool operator==(const MorphSample&) const = default;
	};

	// What a layer wants a skeleton to be: one value per joint, and how much of it there is.
	struct PoseSample
	{
		std::vector<JointPose> Values;
		std::vector<JointCoverage> Coverage;
		std::vector<MorphSample> Morphs; // one per entry too, empty for those without morph targets

		// `jointCount` entries that cover nothing.
		void Reset(size_t jointCount);
		[[nodiscard]] bool operator==(const PoseSample&) const = default;
	};

	// Which track of a clip moves which joint of a skeleton.
	struct JointBinding
	{
		uint32_t Track = 0;
		uint32_t Joint = 0;
	};

	// Binds the joint tracks of `clip` to the joints of `skeleton` by name. A clip with tracks imported for this
	// skeleton (`handle`) uses those only; a clip of another rig binds every joint the skeleton has too.
	[[nodiscard]] std::vector<JointBinding>
	BindJoints(const AnimationClip& clip, const Skeleton& skeleton, AssetHandle handle);

	// The clip at `time` into `sample` (Reset to the joint count first): coverage 1 for what a bound track animates.
	void SampleClip(const AnimationClip& clip, std::span<const JointBinding> bindings, double time, PoseSample& sample);

	// Turns a sample into the differences from `reference` (additive layers): translation minus, rotation
	// inverse(reference) * value, scale divided (1 where the reference's scale is 0). What `reference` does not cover
	// is taken from the rest pose.
	void MakeAdditive(PoseSample& sample, const PoseSample& reference, std::span<const JointPose> rest);

	// How far the value of a crossfade is from the first side's to the second's, `fraction` (0..1) of the way through,
	// when the sides cover that much of it (JointCoverage).
	[[nodiscard]] float CrossfadeShare(float fromCoverage, float toCoverage, float fraction);
	// Crossfade: `sample` becomes `fraction` (0..1) of the way to `target`. Coverage is interpolated; values are
	// weighted by coverage, so a joint that only one side animates keeps that side's value.
	void Crossfade(PoseSample& sample, const PoseSample& target, float fraction);

	// Applies a layer to `pose`. `mask` has one weight per joint, or is empty (all 1). Override moves towards the
	// sample by weight * mask * coverage; Additive adds that much of the differences MakeAdditive made.
	void ApplyLayer(
		std::span<JointPose> pose, const PoseSample& sample, AnimationBlendMode mode, float weight,
		std::span<const float> mask);

	// The morph weights of an additive sample minus those of `reference`; what it does not cover is taken from
	// `rest`. One entry of each per entry of the pose.
	void MakeAdditiveMorphs(PoseSample& sample, const PoseSample& reference, std::span<const std::vector<float>> rest);

	// ApplyLayer for the morph weights of the pose. A weight that only the sample has starts from 0.
	void ApplyMorphLayer(
		std::span<std::vector<float>> weights, const PoseSample& sample, AnimationBlendMode mode, float weight,
		std::span<const float> mask);

	// The weight of every joint under `mask` (see BoneMask); empty for a mask that names nothing. Names that are no
	// joint of the skeleton are added to `unknown`.
	[[nodiscard]] std::vector<float>
	ComputeMaskWeights(const Skeleton& skeleton, const BoneMask& mask, std::vector<std::string>& unknown);
}
