#pragma once

#include "Gambit/Core/UUID.h"
#include "Gambit/Math/Math.h"

#include <cstdint>
#include <string>
#include <vector>

// The components of skeletal animation and tweening (D-042, D-116 to D-119): plain data (D-020); the systems of the
// Animation module do the work.

namespace Gambit
{
	class TypeRegistry;

	enum class AnimationBlendMode : uint8_t
	{
		Override, // replaces what the layers below made, as far as its weight reaches
		Additive  // adds the difference between the clip and the clip's first frame
	};

	// What happens with the movement of the root motion joint (D-120).
	enum class RootMotionMode : uint8_t
	{
		Ignore,          // it stays in the pose
		Extract,         // it is taken out of the pose and given as Pose.RootMotion*
		ApplyToTransform // it is taken out of the pose and moves the animator's entity
	};

	struct BoneWeight
	{
		std::string Joint;
		float Weight = 1.0f; // of the joint and everything below it
	};

	// Which joints a layer moves. A joint takes the weight of the nearest joint at or above it that the mask names:
	// 1 for Include, 0 for Exclude, the number for Weights. A joint with none above it takes 1, or 0 when Include is
	// not empty.
	struct BoneMask
	{
		std::vector<std::string> Include;
		std::vector<std::string> Exclude;
		std::vector<BoneWeight> Weights;
	};

	// A crossfade of a layer: while Duration is above 0, the layer blends from its clip to TargetClip.
	struct AnimationFade
	{
		UUID TargetClip;   // an AnimationClip; null fades the layer out
		double Time = 0.0; // seconds within the target clip
		float Speed = 1.0f;
		bool Loop = true;
		float Duration = 0.0f; // seconds; 0: no crossfade
		float Elapsed = 0.0f;
	};

	struct AnimationLayer
	{
		std::string Name;
		UUID Clip;         // an AnimationClip; null: the layer does nothing
		double Time = 0.0; // seconds within the clip
		float Speed = 1.0f;
		float Weight = 1.0f; // 0..1
		AnimationBlendMode BlendMode = AnimationBlendMode::Override;
		BoneMask Mask;
		bool Loop = true;
		bool Playing = true; // false: the layer holds its pose
		AnimationFade Fade;
	};

	// Plays clips on a skeleton, or on the entities below this one. Layers apply from the first to the last over the
	// skeleton's rest pose.
	struct AnimatorComponent
	{
		UUID Skeleton;           // a Skeleton; null: the clips move entities only
		std::vector<UUID> Clips; // the clips scripts can ask for by name
		std::vector<AnimationLayer> Layers;
		RootMotionMode RootMotion = RootMotionMode::Ignore;
		std::string RootMotionJoint; // empty: the skeleton's
	};

	// The pose of an animator's skeleton as of the last Animation phase, one entry per joint, local to the parent
	// joint. State of the simulation (hashed), written by the AnimationSystem and by overrides; files do not store it.
	struct PoseComponent
	{
		UUID Skeleton;
		std::vector<glm::vec3> Translations;
		std::vector<glm::quat> Rotations;
		std::vector<glm::vec3> Scales;
		// What the root motion joint moved in the last tick, in the space of the animator's entity (Extract and
		// ApplyToTransform).
		glm::vec3 RootMotionTranslation{ 0.0f };
		glm::quat RootMotionRotation{ 1.0f, 0.0f, 0.0f, 0.0f };
	};

	// Draws the entity's MeshRenderer mesh skinned with the pose of an animator: the vertices are in the space of the
	// animator's entity, the entity's own transform does not move them (D-116).
	struct SkinnedMeshComponent
	{
		UUID Animator; // the entity with the Animator
	};

	// Keeps the entity at a joint of an animator's pose.
	struct BoneAttachmentComponent
	{
		UUID Animator; // the entity with the Animator
		std::string Joint;
		glm::vec3 Translation{ 0.0f }; // the offset from the joint
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		glm::vec3 Scale{ 1.0f };
	};

	// How a tween's progress maps to the value: In starts slowly, Out ends slowly, InOut both.
	enum class TweenEasing : uint8_t
	{
		Linear,
		QuadIn,
		QuadOut,
		QuadInOut,
		CubicIn,
		CubicOut,
		CubicInOut,
		SineIn,
		SineOut,
		SineInOut,
		ExpoIn,
		ExpoOut,
		ExpoInOut,
		BackIn, // overshoots
		BackOut,
		BackInOut,
		ElasticIn, // swings past
		ElasticOut,
		ElasticInOut,
		BounceIn,
		BounceOut,
		BounceInOut
	};

	enum class TweenMode : uint8_t
	{
		Once,
		Loop,    // starts over from From
		PingPong // goes back and forth
	};

	// One tweened value.
	struct TweenTrack
	{
		// "Component.Field", further into structs, arrays (by 1-based index) and vectors:
		// "Transform.Translation.y", "Animator.Layers.2.Weight".
		std::string Field;
		std::vector<double> From; // one number per component of the value; empty: what it is when the tween starts
		std::vector<double> To;   // rotations: x, y, z, w
		float Duration = 1.0f;    // seconds
		float Delay = 0.0f;       // seconds before it starts
		float Elapsed = 0.0f;     // seconds since it was made
		TweenEasing Easing = TweenEasing::Linear;
		TweenMode Mode = TweenMode::Once;
	};

	// Values of the entity's components that move over time (D-119). The TweenSystem removes a track that has arrived.
	struct TweenComponent
	{
		std::vector<TweenTrack> Tracks;
	};

	// Registers the components above and their enums and structs: "Animator", "Pose", "SkinnedMesh",
	// "BoneAttachment", "Tween", and the events "AnimationEvent" and "TweenFinished".
	void RegisterAnimationTypes(TypeRegistry& registry);
}
