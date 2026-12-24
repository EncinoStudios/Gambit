#pragma once

#include "Gambit/Animation/Components/AnimationComponents.h"
#include "Gambit/Animation/Pose.h"
#include "Gambit/Animation/PoseMath.h"
#include "Gambit/ECS/World.h"
#include "Gambit/ECS/WorldResource.h"

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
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
		// On top of what the joint has instead of in its place (D-146), in the space of the animator's entity: moved by
		// Translation, turned by Rotation where it is; Scale says nothing.
		bool Offset = false;
	};

	// An entity that clips move (a glTF node that is no joint). The channels a clip has curves for are held by it; the
	// others belong to gameplay.
	struct AnimatedNode
	{
		UUID Entity;
		JointPose Base; // what a held channel was before a clip took it, and goes back to
		bool HoldsTranslation = false;
		bool HoldsRotation = false;
		bool HoldsScale = false;
		std::vector<float> BaseWeights; // the same for morph weights: empty for an entity no clip gives any
		size_t MeshTargets = 0;         // the targets its mesh had then: a reloaded one may have more
		bool HoldsWeights = false;

		[[nodiscard]] bool IsHeld() const noexcept
		{
			return HoldsTranslation || HoldsRotation || HoldsScale || HoldsWeights;
		}
	};

	struct AnimatorState
	{
		AssetHandle Skeleton;            // the one the frozen poses are about
		size_t JointCount = 0;           // its joints in the last tick (an asset may be reloaded with others)
		std::vector<LayerRecord> Layers; // by layer index
		std::vector<JointOverride> Overrides;
		// In the order in which clips took them: their place in a pose, after the joints.
		std::vector<AnimatedNode> Nodes;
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

		// Notes that the IK of `animator` found its target entity `target`; TargetSeen tells apart one that went away
		// (play does that) from one that never existed (a problem).
		void SeeTarget(UUID animator, UUID target) { m_SeenTargets.emplace(animator, target); }
		[[nodiscard]] bool TargetSeen(UUID animator, UUID target) const
		{
			return m_SeenTargets.contains({ animator, target });
		}

		// Records a problem once (the first 100).
		void Report(std::string problem);

		[[nodiscard]] AssetManager* GetAssets() const noexcept { return m_Assets; }
		[[nodiscard]] AnimatorState& GetState(UUID animator) { return m_Animators[animator]; }
		// Forgets animators that are gone.
		void Keep(std::span<const UUID> animators);
		// Drops the overrides no animator took up in their tick: those of disabled ones.
		void DropOverrides();
		// BindJoints, remembered: names are looked up once for a clip and a skeleton and not in every tick of every
		// animator. A reloaded asset is bound anew.
		[[nodiscard]] const std::vector<JointBinding>&
		GetJointBindings(const Ref<AnimationClip>& clip, const Ref<Skeleton>& skeleton);

		// The tick whose Animation phase has run; overrides made later in that tick change the pose at once.
		uint64_t AnimatedTick = 0;
		// Whether the last Animation phase was one of edit mode: poses show, the authored scene stays as it is.
		bool Previewing = false;
		// Whether poses have been made for the animators of the world since the simulation began.
		bool Initialized = false;

	private:
		struct BoundJoints
		{
			std::weak_ptr<AnimationClip> Clip;
			std::weak_ptr<Skeleton> Rig;
			std::vector<JointBinding> Bindings;
		};

		AssetManager* m_Assets = nullptr;
		std::map<UUID, AnimatorState> m_Animators;
		std::vector<std::string> m_Problems;
		std::set<std::string, std::less<>> m_Reported;
		std::map<std::pair<UUID, UUID>, BoundJoints> m_Bindings; // by clip and skeleton
		std::set<std::pair<UUID, UUID>> m_SeenTargets;           // by animator and target entity
	};
}
