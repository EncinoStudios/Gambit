#include "gbpch.h"

#include "Gambit/Animation/Components/AnimationComponents.h"

#include "Gambit/Animation/AnimationEvents.h"
#include "Gambit/Animation/Easing.h"
#include "Gambit/ECS/EventReflection.h"
#include "Gambit/Reflection/TypeRegistry.h"

namespace Gambit
{
	void RegisterAnimationTypes(TypeRegistry& registry)
	{
		registry.RegisterEnum<AnimationBlendMode>("AnimationBlendMode")
			.Value("Override", AnimationBlendMode::Override)
			.Value("Additive", AnimationBlendMode::Additive);
		registry.RegisterEnum<RootMotionMode>("RootMotionMode")
			.Value("Ignore", RootMotionMode::Ignore)
			.Value("Extract", RootMotionMode::Extract)
			.Value("ApplyToTransform", RootMotionMode::ApplyToTransform);

		registry.RegisterStruct<BoneWeight>("BoneWeight")
			.Field("Joint", &BoneWeight::Joint)
			.Field("Weight", &BoneWeight::Weight, Attr::Range{ 0.0, 1.0 });
		registry.RegisterStruct<BoneMask>("BoneMask")
			.Field("Include", &BoneMask::Include)
			.Field("Exclude", &BoneMask::Exclude)
			.Field("Weights", &BoneMask::Weights);
		registry.RegisterStruct<AnimationFade>("AnimationFade")
			.Field("TargetClip", &AnimationFade::TargetClip, Attr::AssetType{ "AnimationClip" })
			.Field("Time", &AnimationFade::Time)
			.Field("Speed", &AnimationFade::Speed)
			.Field("Loop", &AnimationFade::Loop)
			.Field("Duration", &AnimationFade::Duration, Attr::Tooltip{ "Seconds; 0: no crossfade" })
			.Field("Elapsed", &AnimationFade::Elapsed);
		registry.RegisterStruct<AnimationLayer>("AnimationLayer")
			.Field("Name", &AnimationLayer::Name)
			.Field("Clip", &AnimationLayer::Clip, Attr::AssetType{ "AnimationClip" })
			.Field("Time", &AnimationLayer::Time)
			.Field("Speed", &AnimationLayer::Speed)
			.Field("Weight", &AnimationLayer::Weight, Attr::Range{ 0.0, 1.0 })
			.Field("BlendMode", &AnimationLayer::BlendMode)
			.Field("Mask", &AnimationLayer::Mask)
			.Field("Loop", &AnimationLayer::Loop)
			.Field("Playing", &AnimationLayer::Playing)
			.Field("Fade", &AnimationLayer::Fade);

		registry.RegisterComponent<AnimatorComponent>("Animator")
			.Field("Skeleton", &AnimatorComponent::Skeleton, Attr::AssetType{ "Skeleton" })
			.Field("Clips", &AnimatorComponent::Clips, Attr::AssetType{ "AnimationClip" })
			.Field("Layers", &AnimatorComponent::Layers)
			.Field("RootMotion", &AnimatorComponent::RootMotion)
			.Field("RootMotionJoint", &AnimatorComponent::RootMotionJoint);
		registry.RegisterComponent<PoseComponent>("Pose", ComponentFlags::EditorVisible | ComponentFlags::Removable)
			.Field("Skeleton", &PoseComponent::Skeleton, Attr::AssetType{ "Skeleton" }, Attr::ReadOnly{})
			.Field("Translations", &PoseComponent::Translations, Attr::ReadOnly{})
			.Field("Rotations", &PoseComponent::Rotations, Attr::ReadOnly{})
			.Field("Scales", &PoseComponent::Scales, Attr::ReadOnly{})
			.Field("RootMotionTranslation", &PoseComponent::RootMotionTranslation, Attr::ReadOnly{})
			.Field("RootMotionRotation", &PoseComponent::RootMotionRotation, Attr::ReadOnly{});
		registry.RegisterComponent<SkinnedMeshComponent>("SkinnedMesh")
			.Field("Animator", &SkinnedMeshComponent::Animator);
		registry.RegisterComponent<BoneAttachmentComponent>("BoneAttachment")
			.Field("Animator", &BoneAttachmentComponent::Animator)
			.Field("Joint", &BoneAttachmentComponent::Joint)
			.Field("Translation", &BoneAttachmentComponent::Translation)
			.Field("Rotation", &BoneAttachmentComponent::Rotation)
			.Field("Scale", &BoneAttachmentComponent::Scale);

		registry.RegisterStruct<IKTarget>("IKTarget")
			.Field("Entity", &IKTarget::Entity, Attr::Tooltip{ "Empty: Position and Rotation are in the world" })
			.Field("Position", &IKTarget::Position)
			.Field("Rotation", &IKTarget::Rotation);
		registry.RegisterStruct<LookAtJoint>("LookAtJoint")
			.Field("Joint", &LookAtJoint::Joint)
			.Field("Share", &LookAtJoint::Share, Attr::Range{ 0.0, 1000.0 });
		registry.RegisterStruct<LookAtAim>("LookAtAim")
			.Field("Joints", &LookAtAim::Joints)
			.Field("Target", &LookAtAim::Target)
			.Field("Forward", &LookAtAim::Forward)
			.Field("Up", &LookAtAim::Up)
			.Field("MaxAngle", &LookAtAim::MaxAngle, Attr::Range{ 0.0, 180.0 }, Attr::Tooltip{ "Degrees" })
			.Field("Weight", &LookAtAim::Weight, Attr::Range{ 0.0, 1.0 });
		registry.RegisterStruct<IKChainLimit>("IKChainLimit")
			.Field("Joint", &IKChainLimit::Joint)
			.Field("ConeAngle", &IKChainLimit::ConeAngle, Attr::Range{ 0.0, 180.0 }, Attr::Tooltip{ "Degrees" })
			.Field("HingeAxis", &IKChainLimit::HingeAxis, Attr::Tooltip{ "Zero: no hinge" })
			.Field("MinAngle", &IKChainLimit::MinAngle, Attr::Range{ -180.0, 180.0 })
			.Field("MaxAngle", &IKChainLimit::MaxAngle, Attr::Range{ -180.0, 180.0 });
		registry.RegisterStruct<IKChainGoal>("IKChainGoal")
			.Field("Root", &IKChainGoal::Root)
			.Field("Tip", &IKChainGoal::Tip)
			.Field("Target", &IKChainGoal::Target)
			.Field("Iterations", &IKChainGoal::Iterations, Attr::Range{ 0.0, 100.0 })
			.Field("Tolerance", &IKChainGoal::Tolerance)
			.Field("Weight", &IKChainGoal::Weight, Attr::Range{ 0.0, 1.0 })
			.Field("Limits", &IKChainGoal::Limits);
		registry.RegisterStruct<IKLimb>("IKLimb")
			.Field("End", &IKLimb::End)
			.Field("Mid", &IKLimb::Mid, Attr::Tooltip{ "Empty: the parent of End" })
			.Field("Root", &IKLimb::Root, Attr::Tooltip{ "Empty: the parent of Mid" })
			.Field(
				"FromPose", &IKLimb::FromPose,
				Attr::Tooltip{ "The target is where the pose has End, moved and turned by Target in the world's axes" })
			.Field("Target", &IKLimb::Target)
			.Field("UsePole", &IKLimb::UsePole)
			.Field("Pole", &IKLimb::Pole)
			.Field("Softness", &IKLimb::Softness, Attr::Range{ 0.0, 1.0 })
			.Field("Weight", &IKLimb::Weight, Attr::Range{ 0.0, 1.0 })
			.Field("RotationWeight", &IKLimb::RotationWeight, Attr::Range{ 0.0, 1.0 });
		registry.RegisterComponent<LookAtComponent>("LookAt").Field("Aims", &LookAtComponent::Aims);
		registry.RegisterComponent<ChainIKComponent>("ChainIK").Field("Chains", &ChainIKComponent::Chains);
		registry.RegisterComponent<TwoBoneIKComponent>("TwoBoneIK").Field("Limbs", &TwoBoneIKComponent::Limbs);

		auto easing = registry.RegisterEnum<TweenEasing>("TweenEasing");
		for (const TweenEasing value : GetTweenEasings())
		{
			easing.Value(ToString(value), value);
		}
		registry.RegisterEnum<TweenMode>("TweenMode")
			.Value("Once", TweenMode::Once)
			.Value("Loop", TweenMode::Loop)
			.Value("PingPong", TweenMode::PingPong);
		registry.RegisterStruct<TweenTrack>("TweenTrack")
			.Field("Field", &TweenTrack::Field)
			.Field("From", &TweenTrack::From, Attr::Tooltip{ "Empty: the value when the tween starts" })
			.Field("To", &TweenTrack::To)
			.Field("Duration", &TweenTrack::Duration)
			.Field("Delay", &TweenTrack::Delay)
			.Field("Elapsed", &TweenTrack::Elapsed)
			.Field("Easing", &TweenTrack::Easing)
			.Field("Mode", &TweenTrack::Mode);
		registry.RegisterComponent<TweenComponent>("Tween").Field("Tracks", &TweenComponent::Tracks);

		registry.RegisterStruct<TweenFinishedEvent>("TweenFinished")
			.Field("Entity", &TweenFinishedEvent::Entity)
			.Field("Field", &TweenFinishedEvent::Field);
		RegisterWorldEvent<TweenFinishedEvent>(registry);

		registry.RegisterStruct<AnimationEvent>("AnimationEvent")
			.Field("Entity", &AnimationEvent::Entity)
			.Field("Layer", &AnimationEvent::Layer)
			.Field("Clip", &AnimationEvent::Clip)
			.Field("Name", &AnimationEvent::Name)
			.Field("Time", &AnimationEvent::Time)
			.Field("Weight", &AnimationEvent::Weight);
		RegisterWorldEvent<AnimationEvent>(registry);
	}
}
