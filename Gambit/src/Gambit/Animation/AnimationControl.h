#pragma once

#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Animation/Skeleton.h"
#include "Gambit/Core/Result.h"
#include "Gambit/ECS/Entity.h"

#include <optional>
#include <string>
#include <string_view>

// What gameplay does with animators (scripts use it through the Animation table).

namespace Gambit
{
	struct PlayOptions
	{
		std::string Layer;          // a layer's name; empty: the first. A name that no layer has makes a new layer.
		float Fade = 0.0f;          // seconds of crossfade from what the layer plays
		std::optional<bool> Loop;   // default true
		std::optional<float> Speed; // default 1
	};

	// Starts `clip` (an AnimationClip) on a layer of the entity's Animator: from its beginning (from its end when it
	// plays backwards), at once or over a crossfade. With a crossfade, a clip that the layer already plays (or is
	// fading to) goes on as it is. Returns the layer's index.
	[[nodiscard]] Result<size_t> PlayClip(World& world, Entity entity, UUID clip, const PlayOptions& options);
	// Stops the layer of that index (FindLayer), at once or fading out over `fade` seconds. What only this layer
	// animated goes back to the rest pose; entities that its clip moved go back to where they were. Fails for a layer
	// the animator does not have.
	[[nodiscard]] Result<void> StopLayer(World& world, Entity entity, size_t layer, float fade);
	// The index of the layer of that name (the first layer for an empty name).
	[[nodiscard]] std::optional<size_t> FindLayer(const AnimatorComponent& animator, std::string_view name);
	// The clip of that name among Animator.Clips.
	[[nodiscard]] Result<UUID> FindClip(World& world, Entity entity, std::string_view name);

	// The skeleton of the entity's Animator; fails without an Animator or a skeleton that loads.
	[[nodiscard]] Result<Ref<Skeleton>> FindSkeleton(World& world, Entity entity);
	[[nodiscard]] Result<uint32_t> FindJoint(World& world, Entity entity, std::string_view name);
	// A joint's pose as of the last Animation phase, relative to its parent joint (the rest pose before the first).
	[[nodiscard]] Result<JointPose> GetJointLocal(World& world, Entity entity, uint32_t joint);
	// The joint's transform relative to the animator's entity.
	[[nodiscard]] Result<glm::mat4> GetJointModel(World& world, Entity entity, uint32_t joint);
	// Changes a joint for one tick (D-117): made before the Animation phase of a tick (or between ticks) it applies
	// to the next sampled pose; made after it, the pose changes at once.
	[[nodiscard]] Result<void> OverrideJoint(World& world, Entity entity, const JointOverride& change);

	// Applies one override to the locals of a skeleton.
	void ApplyOverride(const Skeleton& skeleton, std::span<JointPose> pose, const JointOverride& change);
	// The same for an offset, on one joint: `parent` is the matrix of what the joint is relative to.
	void ApplyOffset(const glm::mat4& parent, JointPose& local, const JointOverride& change);
	// The pose a PoseComponent holds (empty when its arrays do not have `jointCount` entries).
	[[nodiscard]] std::vector<JointPose> ReadPose(const PoseComponent& component, size_t jointCount);
	void WritePose(PoseComponent& component, AssetHandle skeleton, std::span<const JointPose> pose);
}
