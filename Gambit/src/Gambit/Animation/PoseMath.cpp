#include "gbpch.h"

#include "Gambit/Animation/PoseMath.h"

#include "Gambit/Core/Assert.h"
#include "Gambit/Math/DMath.h"

#include <algorithm>
#include <cmath>

namespace Gambit
{
	namespace
	{
		const glm::quat Identity{ 1.0f, 0.0f, 0.0f, 0.0f };

		// Of q and -q (the same rotation) the one whose first non-zero of w, x, y, z is positive, so that a blend does
		// not depend on which of the two it was given, not even at 180 degrees.
		glm::quat Canonical(const glm::quat& q)
		{
			const float sign = q.w != 0.0f ? q.w : q.x != 0.0f ? q.x : q.y != 0.0f ? q.y : q.z;
			return sign < 0.0f ? glm::quat(-q.w, -q.x, -q.y, -q.z) : q;
		}

		// `amount` of the way from `from` to `to`; the ends are exact.
		glm::quat Turn(const glm::quat& from, const glm::quat& to, float amount)
		{
			if (amount <= 0.0f)
			{
				return from;
			}
			if (amount >= 1.0f)
			{
				return Canonical(to);
			}
			return DMath::Slerp(Canonical(from), Canonical(to), amount);
		}

		glm::vec3 Mix(const glm::vec3& from, const glm::vec3& to, float amount)
		{
			if (amount <= 0.0f)
			{
				return from;
			}
			return amount >= 1.0f ? to : from + (to - from) * amount;
		}

		float Clamp01(float value)
		{
			return value > 0.0f ? std::min(value, 1.0f) : 0.0f; // NaN is 0
		}
	}

	void PoseSample::Reset(size_t jointCount)
	{
		Values.assign(jointCount, JointPose());
		Coverage.assign(jointCount, JointCoverage());
		Morphs.assign(jointCount, MorphSample());
	}

	std::vector<JointBinding> BindJoints(const AnimationClip& clip, const Skeleton& skeleton, AssetHandle handle)
	{
		const std::vector<AnimationTrack>& tracks = clip.GetTracks();
		const bool own = std::ranges::any_of(
			tracks, [handle](const AnimationTrack& track) { return track.IsJoint() && track.Skeleton == handle; });
		std::vector<JointBinding> bindings;
		std::vector<bool> bound(skeleton.GetJointCount(), false);
		for (size_t index = 0; index < tracks.size(); ++index)
		{
			const AnimationTrack& track = tracks[index];
			if (!track.IsJoint() || (own && track.Skeleton != handle))
			{
				continue;
			}
			if (const std::optional<uint32_t> joint = skeleton.FindJoint(track.Joint); joint && !bound[*joint])
			{
				bound[*joint] = true;
				bindings.push_back({ static_cast<uint32_t>(index), *joint });
			}
		}
		return bindings;
	}

	void SampleClip(const AnimationClip& clip, std::span<const JointBinding> bindings, double time, PoseSample& sample)
	{
		const auto sampleVector = [time](const AnimationCurve& curve, glm::vec3& value, float& coverage) {
			curve.Sample(time, std::span<float>(&value.x, 3));
			coverage = 1.0f;
		};
		for (const JointBinding& binding : bindings)
		{
			const AnimationTrack& track = clip.GetTracks()[binding.Track];
			if (track.Weights)
			{
				MorphSample& morph = sample.Morphs[binding.Joint];
				morph.Weights.resize(track.Weights->Width);
				track.Weights->Sample(time, morph.Weights);
				morph.Coverage = 1.0f;
			}
			JointPose& value = sample.Values[binding.Joint];
			JointCoverage& coverage = sample.Coverage[binding.Joint];
			if (track.Translation)
			{
				sampleVector(*track.Translation, value.Translation, coverage.Translation);
			}
			if (track.Rotation)
			{
				value.Rotation = track.Rotation->SampleRotation(time);
				coverage.Rotation = 1.0f;
			}
			if (track.Scale)
			{
				sampleVector(*track.Scale, value.Scale, coverage.Scale);
			}
		}
	}

	void MakeAdditive(PoseSample& sample, const PoseSample& reference, std::span<const JointPose> rest)
	{
		GB_CORE_ASSERT(
			sample.Values.size() == reference.Values.size() && sample.Values.size() == rest.size(),
			"one entry per joint");
		for (size_t joint = 0; joint < sample.Values.size(); ++joint)
		{
			JointPose& value = sample.Values[joint];
			const JointCoverage& coverage = sample.Coverage[joint];
			const JointCoverage& has = reference.Coverage[joint];
			const JointPose& base = reference.Values[joint];
			const glm::vec3 translation = has.Translation > 0.0f ? base.Translation : rest[joint].Translation;
			const glm::quat rotation = has.Rotation > 0.0f ? base.Rotation : rest[joint].Rotation;
			const glm::vec3 scale = has.Scale > 0.0f ? base.Scale : rest[joint].Scale;
			value.Translation = coverage.Translation > 0.0f ? value.Translation - translation : glm::vec3(0.0f);
			value.Rotation =
				coverage.Rotation > 0.0f ? DMath::Normalize(glm::conjugate(rotation) * value.Rotation) : Identity;
			for (int axis = 0; axis < 3; ++axis)
			{
				value.Scale[axis] =
					coverage.Scale > 0.0f && std::abs(scale[axis]) > 1e-6f ? value.Scale[axis] / scale[axis] : 1.0f;
			}
		}
	}

	float CrossfadeShare(float fromCoverage, float toCoverage, float fraction)
	{
		const float f = Clamp01(fraction);
		const float from = fromCoverage * (1.0f - f);
		const float to = toCoverage * f;
		return from + to > 0.0f ? to / (from + to) : (fromCoverage > 0.0f ? 0.0f : 1.0f);
	}

	void Crossfade(PoseSample& sample, const PoseSample& target, float fraction)
	{
		GB_CORE_ASSERT(sample.Values.size() == target.Values.size(), "one entry per joint");
		const float f = Clamp01(fraction);
		// The coverage of the result, and how far the value goes from `sample`'s to `target`'s.
		const auto combine = [f](float from, float to, float& share) {
			share = CrossfadeShare(from, to, f);
			return from * (1.0f - f) + to * f;
		};
		for (size_t joint = 0; joint < sample.Values.size(); ++joint)
		{
			JointPose& value = sample.Values[joint];
			const JointPose& other = target.Values[joint];
			JointCoverage& coverage = sample.Coverage[joint];
			const JointCoverage& wanted = target.Coverage[joint];
			float share = 0.0f;
			coverage.Translation = combine(coverage.Translation, wanted.Translation, share);
			value.Translation = Mix(value.Translation, other.Translation, share);
			coverage.Rotation = combine(coverage.Rotation, wanted.Rotation, share);
			value.Rotation = Turn(value.Rotation, other.Rotation, share);
			coverage.Scale = combine(coverage.Scale, wanted.Scale, share);
			value.Scale = Mix(value.Scale, other.Scale, share);
		}
		for (size_t entry = 0; entry < sample.Morphs.size(); ++entry)
		{
			MorphSample& value = sample.Morphs[entry];
			const MorphSample& other = target.Morphs[entry];
			if (value.Coverage <= 0.0f && other.Coverage <= 0.0f)
			{
				continue;
			}
			float share = 0.0f;
			value.Coverage = combine(value.Coverage, other.Coverage, share);
			// A side that says nothing has no weights to go towards or away from.
			value.Weights.resize(std::max(value.Weights.size(), other.Weights.size()), 0.0f);
			for (size_t index = 0; index < other.Weights.size(); ++index)
			{
				float& number = value.Weights[index];
				number = share >= 1.0f ? other.Weights[index] : number + (other.Weights[index] - number) * share;
			}
		}
	}

	void MakeAdditiveMorphs(PoseSample& sample, const PoseSample& reference, std::span<const std::vector<float>> rest)
	{
		GB_CORE_ASSERT(sample.Morphs.size() == rest.size(), "one entry per joint");
		for (size_t entry = 0; entry < sample.Morphs.size(); ++entry)
		{
			MorphSample& value = sample.Morphs[entry];
			const MorphSample& has = reference.Morphs[entry];
			const std::vector<float>& base = has.Coverage > 0.0f ? has.Weights : rest[entry];
			for (size_t index = 0; index < std::min(base.size(), value.Weights.size()); ++index)
			{
				value.Weights[index] -= base[index];
			}
		}
	}

	void ApplyMorphLayer(
		std::span<std::vector<float>> weights, const PoseSample& sample, AnimationBlendMode mode, float weight,
		std::span<const float> mask)
	{
		GB_CORE_ASSERT(weights.size() == sample.Morphs.size(), "one entry per joint");
		for (size_t entry = 0; entry < weights.size(); ++entry)
		{
			const MorphSample& value = sample.Morphs[entry];
			const float amount = Clamp01(weight) * (mask.empty() ? 1.0f : mask[entry]) * value.Coverage;
			if (amount <= 0.0f)
			{
				continue;
			}
			std::vector<float>& out = weights[entry];
			out.resize(std::max(out.size(), value.Weights.size()), 0.0f);
			for (size_t index = 0; index < value.Weights.size(); ++index)
			{
				if (mode == AnimationBlendMode::Additive)
				{
					out[index] += value.Weights[index] * amount;
				}
				else
				{
					out[index] = amount >= 1.0f ? value.Weights[index]
												: out[index] + (value.Weights[index] - out[index]) * amount;
				}
			}
		}
	}

	void ApplyLayer(
		std::span<JointPose> pose, const PoseSample& sample, AnimationBlendMode mode, float weight,
		std::span<const float> mask)
	{
		GB_CORE_ASSERT(
			pose.size() == sample.Values.size() && (mask.empty() || mask.size() == pose.size()), "one entry per joint");
		for (size_t joint = 0; joint < pose.size(); ++joint)
		{
			const float amount = Clamp01(weight) * (mask.empty() ? 1.0f : mask[joint]);
			const float translation = amount * sample.Coverage[joint].Translation;
			const float rotation = amount * sample.Coverage[joint].Rotation;
			const float scale = amount * sample.Coverage[joint].Scale;
			JointPose& out = pose[joint];
			const JointPose& value = sample.Values[joint];
			if (mode == AnimationBlendMode::Override)
			{
				out.Translation = Mix(out.Translation, value.Translation, translation);
				out.Rotation = Turn(out.Rotation, value.Rotation, rotation);
				out.Scale = Mix(out.Scale, value.Scale, scale);
				continue;
			}
			if (translation > 0.0f)
			{
				out.Translation += value.Translation * translation;
			}
			if (rotation > 0.0f)
			{
				out.Rotation = DMath::Normalize(out.Rotation * Turn(Identity, value.Rotation, rotation));
			}
			out.Scale *= Mix(glm::vec3(1.0f), value.Scale, scale);
		}
	}

	std::vector<float>
	ComputeMaskWeights(const Skeleton& skeleton, const BoneMask& mask, std::vector<std::string>& unknown)
	{
		if (mask.Include.empty() && mask.Exclude.empty() && mask.Weights.empty())
		{
			return {};
		}
		std::vector<std::optional<float>> named(skeleton.GetJointCount());
		const auto name = [&](const std::string& joint, float weight) {
			if (const std::optional<uint32_t> index = skeleton.FindJoint(joint))
			{
				named[*index] = weight;
			}
			else
			{
				unknown.push_back(joint);
			}
		};
		// Later lists win: Include, then Weights, then Exclude.
		for (const std::string& joint : mask.Include)
		{
			name(joint, 1.0f);
		}
		for (const BoneWeight& entry : mask.Weights)
		{
			name(entry.Joint, Clamp01(entry.Weight));
		}
		for (const std::string& joint : mask.Exclude)
		{
			name(joint, 0.0f);
		}
		std::vector<float> weights(skeleton.GetJointCount());
		for (size_t joint = 0; joint < weights.size(); ++joint)
		{
			const int32_t parent = skeleton.GetJoints()[joint].Parent;
			const float inherited =
				parent >= 0 ? weights[static_cast<size_t>(parent)] : (mask.Include.empty() ? 1.0f : 0.0f);
			weights[joint] = named[joint].value_or(inherited);
		}
		return weights;
	}
}
