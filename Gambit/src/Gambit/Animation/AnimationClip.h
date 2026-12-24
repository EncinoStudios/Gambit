#pragma once

#include "Gambit/Asset/Asset.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Math/Math.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Gambit
{
	// glTF's sampler interpolations.
	enum class Interpolation : uint8_t
	{
		Linear, // rotations: spherical, along the shorter arc
		Step,
		CubicSpline // Hermite with the file's tangents, scaled by the length of the interval
	};

	// The keys of one animated value: `Width` numbers per key (3 for translations and scales, 4 for rotations as
	// x, y, z, w, one per morph target for weights). CubicSpline keys are in-tangent, value, out-tangent (3 * Width
	// numbers).
	struct AnimationCurve
	{
		Interpolation Mode = Interpolation::Linear;
		uint32_t Width = 0;
		std::vector<float> Times; // seconds, strictly increasing, not negative
		std::vector<float> Values;

		// Checks the invariants above (and that every number is finite).
		[[nodiscard]] Result<void> Validate() const;
		// The value at `time` into `out` (Width numbers): the first key's before it, the last key's after it.
		void Sample(double time, std::span<float> out) const;
		// The same for a rotation (Width 4): unit length; Linear follows the shorter arc (DMath, D-011).
		[[nodiscard]] glm::quat SampleRotation(double time) const;
	};

	// What a clip does to one target: a joint of a skeleton, or an entity below the animator's (nodes that no skin
	// uses, D-116). At play time a joint track binds to the joint of that name; a track that names no joint of the
	// playing skeleton moves the entity at Path below the animator's entity (by names), if there is one.
	struct AnimationTrack
	{
		std::string Joint;             // the joint's name; empty for node tracks
		AssetHandle Skeleton;          // the skeleton the joint was imported into; null for node tracks
		std::vector<std::string> Path; // node tracks: entity names below the animator's entity (empty: that entity)
		std::optional<AnimationCurve> Translation;
		std::optional<AnimationCurve> Rotation;
		std::optional<AnimationCurve> Scale;
		std::optional<AnimationCurve> Weights; // morph target weights (D-140)
		// Weights of a skinned mesh: they move the entity named Path.back() that the animator skins, wherever it is.
		bool SkinnedMesh = false;

		[[nodiscard]] bool IsJoint() const noexcept { return !Joint.empty(); }
	};

	// A named moment of a clip.
	struct AnimationMarker
	{
		double Time = 0.0; // seconds, within [0, duration]
		std::string Name;
	};

	// A sampled animation (D-042): a sub-asset of a model.
	class AnimationClip final : public Asset
	{
	public:
		static constexpr AssetType StaticType = AssetType::AnimationClip;

		// Every curve of the tracks must pass Validate (verified). Events are sorted by time (stably) and clamped into
		// the duration, which is the latest key of any curve. `problems` says what of the file is missing from the
		// clip; whoever plays it reports them (D-113).
		AnimationClip(
			std::string name, std::vector<AnimationTrack> tracks, std::vector<AnimationMarker> events = {},
			std::vector<std::string> problems = {});

		[[nodiscard]] AssetType GetType() const noexcept override { return StaticType; }

		[[nodiscard]] const std::string& GetName() const noexcept { return m_Name; }
		[[nodiscard]] double GetDuration() const noexcept { return m_Duration; }
		[[nodiscard]] const std::vector<AnimationTrack>& GetTracks() const noexcept { return m_Tracks; }
		[[nodiscard]] const std::vector<AnimationMarker>& GetEvents() const noexcept { return m_Events; }
		[[nodiscard]] const std::vector<std::string>& GetProblems() const noexcept { return m_Problems; }

	private:
		std::string m_Name;
		std::vector<AnimationTrack> m_Tracks;
		std::vector<AnimationMarker> m_Events;
		std::vector<std::string> m_Problems;
		double m_Duration = 0.0;
	};
}
