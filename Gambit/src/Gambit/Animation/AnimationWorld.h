#pragma once

#include "Gambit/Animation/Components/AnimationComponents.h"
#include "Gambit/Animation/Pose.h"
#include "Gambit/Animation/PoseMath.h"
#include "Gambit/ECS/World.h"
#include "Gambit/ECS/WorldResource.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace Gambit
{
	class AssetManager;

	// What the AnimationSystem remembers of a layer from one tick to the next.
	struct LayerRecord
	{
		UUID Clip;         // the layer's clip in the last tick; another one now starts anew
		double Time = 0.0; // its time after the last tick
		bool Started = false;
		UUID FadeClip; // the running crossfade of the last tick: none while FadeDuration is 0
		double FadeTime = 0.0;
		float FadeElapsed = 0.0f;
		float FadeDuration = 0.0f;
		bool FadeStarted = false;
		// The pose a crossfade started from, when it interrupted another one.
		std::optional<PoseSample> Frozen;
	};

	// A gameplay change of one joint for one tick (D-117).
	struct JointOverride
	{
		uint32_t Joint = 0;
		std::optional<glm::vec3> Translation;
		std::optional<glm::quat> Rotation;
		std::optional<glm::vec3> Scale;
		bool ModelSpace = false; // relative to the animator's entity instead of the parent joint
	};

	struct AnimatorState
	{
		AssetHandle Skeleton;            // the one the records are about
		std::vector<LayerRecord> Layers; // by layer index
		std::vector<JointOverride> Overrides;
		// The entities that clips move, each with its transform from before the first clip did, in the order in which
		// they were first moved: their place in a pose, after the joints.
		std::vector<std::pair<UUID, JointPose>> Nodes;
	};

	// The state of the animation module that no component shows (D-117): copied with the world.
	class AnimationWorld final : public IWorldResource
	{
	public:
		// `assets` may be null (no clip or skeleton can then be loaded); it must outlive the world.
		explicit AnimationWorld(AssetManager* assets)
			: m_Assets(assets)
		{}

		[[nodiscard]] static AnimationWorld* Find(const World& world) noexcept
		{
			return world.FindResource<AnimationWorld>();
		}

		[[nodiscard]] Scope<IWorldResource> Clone() const override;
		void Reset() override;
		[[nodiscard]] std::span<const std::string> GetProblems() const noexcept override { return m_Problems; }

		// Records a problem once (the first 100).
		void Report(std::string problem);

		[[nodiscard]] AssetManager* GetAssets() const noexcept { return m_Assets; }
		[[nodiscard]] AnimatorState& GetState(UUID animator) { return m_Animators[animator]; }
		// Forgets animators that are gone.
		void Keep(std::span<const UUID> animators);

		// The tick whose Animation phase has run; overrides made later in that tick change the pose at once.
		uint64_t AnimatedTick = 0;
		// Whether poses have been made for the animators of the world since the simulation began.
		bool Initialized = false;

	private:
		AssetManager* m_Assets = nullptr;
		std::map<UUID, AnimatorState> m_Animators;
		std::vector<std::string> m_Problems;
		std::set<std::string, std::less<>> m_Reported;
	};
}
