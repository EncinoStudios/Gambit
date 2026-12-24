#include "gbpch.h"

#include "Gambit/Animation/AnimationControl.h"

#include "Gambit/Animation/IK.h"
#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Math/DMath.h"

#include <cmath>

namespace Gambit
{
	namespace
	{
		Result<AnimatorComponent*> FindAnimator(Entity entity)
		{
			AnimatorComponent* animator = entity ? entity.TryGetComponent<AnimatorComponent>() : nullptr;
			if (animator == nullptr)
			{
				return Error("the entity has no Animator");
			}
			return animator;
		}

		Result<AssetManager*> FindAssets(const World& world)
		{
			const AnimationWorld* animation = AnimationWorld::Find(world);
			if (animation == nullptr || animation->GetAssets() == nullptr)
			{
				return Error("the world has no animation running with assets");
			}
			return animation->GetAssets();
		}

		// Makes the layer's next tick a new start.
		void Restart(World& world, Entity entity, size_t layer)
		{
			if (AnimationWorld* animation = AnimationWorld::Find(world))
			{
				AnimatorState& state = animation->GetState(entity.GetUUID());
				if (layer < state.Layers.size())
				{
					state.Layers[layer] = LayerRecord();
				}
			}
		}
	}

	namespace
	{
		// Where a clip starts: a clip played backwards at its end.
		double GetStartTime(const World& world, UUID clip, float speed)
		{
			const Result<AssetManager*> assets = FindAssets(world);
			if (!(speed < 0.0f) || !clip.IsValid() || !assets)
			{
				return 0.0;
			}
			const Ref<AnimationClip> loaded = (*assets)->GetAsset<AnimationClip>(clip);
			return loaded != nullptr ? loaded->GetDuration() : 0.0;
		}
	}

	std::optional<size_t> FindLayer(const AnimatorComponent& animator, std::string_view name)
	{
		for (size_t index = 0; index < animator.Layers.size(); ++index)
		{
			if (name.empty() || animator.Layers[index].Name == name)
			{
				return index;
			}
		}
		return std::nullopt;
	}

	Result<size_t> PlayClip(World& world, Entity entity, UUID clip, const PlayOptions& options)
	{
		const Result<AnimatorComponent*> found = FindAnimator(entity);
		if (!found)
		{
			return found.GetError();
		}
		if (!std::isfinite(options.Fade) || options.Fade < 0.0f || (options.Speed && !std::isfinite(*options.Speed)))
		{
			return Error("the fade must not be negative, and fade and speed must be finite");
		}
		AnimatorComponent& animator = **found;
		std::optional<size_t> index = FindLayer(animator, options.Layer);
		if (!index)
		{
			index = animator.Layers.size();
			animator.Layers.emplace_back().Name = options.Layer.empty() ? "Base" : options.Layer;
		}
		AnimationLayer& layer = animator.Layers[*index];
		const bool fading = layer.Fade.Duration > 0.0f;
		if (options.Fade > 0.0f)
		{
			if (fading ? layer.Fade.TargetClip == clip : layer.Clip == clip)
			{
				// Already on its way there: only what was asked for changes.
				(fading ? layer.Fade.Speed : layer.Speed) =
					options.Speed.value_or(fading ? layer.Fade.Speed : layer.Speed);
				(fading ? layer.Fade.Loop : layer.Loop) = options.Loop.value_or(fading ? layer.Fade.Loop : layer.Loop);
			}
			else
			{
				layer.Fade = AnimationFade();
				layer.Fade.TargetClip = clip;
				layer.Fade.Speed = options.Speed.value_or(1.0f);
				layer.Fade.Time = GetStartTime(world, clip, layer.Fade.Speed);
				layer.Fade.Loop = options.Loop.value_or(true);
				layer.Fade.Duration = options.Fade;
			}
			layer.Playing = true;
			return *index;
		}
		layer.Clip = clip;
		layer.Speed = options.Speed.value_or(1.0f);
		layer.Time = GetStartTime(world, clip, layer.Speed);
		layer.Loop = options.Loop.value_or(true);
		layer.Playing = true;
		layer.Fade = AnimationFade();
		Restart(world, entity, *index);
		return *index;
	}

	Result<void> StopLayer(World& world, Entity entity, size_t index, float fade)
	{
		const Result<AnimatorComponent*> found = FindAnimator(entity);
		if (!found)
		{
			return found.GetError();
		}
		if (index >= (*found)->Layers.size())
		{
			return Error::Format("the animator has no layer {}", index);
		}
		if (!std::isfinite(fade) || fade < 0.0f)
		{
			return Error("the fade must be finite and not negative");
		}
		AnimationLayer& layer = (*found)->Layers[index];
		const bool fading = layer.Fade.Duration > 0.0f;
		if (fade > 0.0f && fading && !layer.Fade.TargetClip.IsValid())
		{
			return {}; // already on its way out: asking for it every tick must not hold it back
		}
		layer.Fade = AnimationFade();
		if (fade > 0.0f && (layer.Clip.IsValid() || fading))
		{
			layer.Fade.Duration = fade;
			layer.Playing = true;
		}
		else
		{
			layer.Clip = UUID();
			layer.Time = 0.0;
			Restart(world, entity, index);
		}
		return {};
	}

	Result<UUID> FindClip(World& world, Entity entity, std::string_view name)
	{
		const Result<AnimatorComponent*> animator = FindAnimator(entity);
		if (!animator)
		{
			return animator.GetError();
		}
		const Result<AssetManager*> assets = FindAssets(world);
		if (!assets)
		{
			return assets.GetError();
		}
		std::string known;
		for (const UUID handle : (*animator)->Clips)
		{
			if (const Ref<AnimationClip> clip = (*assets)->GetAsset<AnimationClip>(handle))
			{
				if (clip->GetName() == name)
				{
					return handle;
				}
				known += std::format("{}'{}'", known.empty() ? "" : ", ", clip->GetName());
			}
		}
		return Error::Format(
			"the animator has no clip '{}' (Animator.Clips has {})", name, known.empty() ? "none" : known);
	}

	Result<Ref<Skeleton>> FindSkeleton(World& world, Entity entity)
	{
		const Result<AnimatorComponent*> animator = FindAnimator(entity);
		if (!animator)
		{
			return animator.GetError();
		}
		const Result<AssetManager*> assets = FindAssets(world);
		if (!assets)
		{
			return assets.GetError();
		}
		Ref<Skeleton> skeleton =
			(*animator)->Skeleton.IsValid() ? (*assets)->GetAsset<Skeleton>((*animator)->Skeleton) : nullptr;
		if (skeleton == nullptr)
		{
			return Error("the Animator has no skeleton that loads");
		}
		return skeleton;
	}

	Result<uint32_t> FindJoint(World& world, Entity entity, std::string_view name)
	{
		const Result<Ref<Skeleton>> skeleton = FindSkeleton(world, entity);
		if (!skeleton)
		{
			return skeleton.GetError();
		}
		const std::optional<uint32_t> joint = (*skeleton)->FindJoint(name);
		if (!joint)
		{
			return Error::Format("the skeleton has no joint '{}'", name);
		}
		return *joint;
	}

	std::vector<JointPose> ReadPose(const PoseComponent& component, size_t jointCount)
	{
		std::vector<JointPose> pose;
		if (component.Translations.size() == jointCount && component.Rotations.size() == jointCount
		    && component.Scales.size() == jointCount)
		{
			pose.resize(jointCount);
			for (size_t joint = 0; joint < jointCount; ++joint)
			{
				pose[joint] = { component.Translations[joint], component.Rotations[joint], component.Scales[joint] };
			}
		}
		return pose;
	}

	void WritePose(PoseComponent& component, AssetHandle skeleton, std::span<const JointPose> pose)
	{
		component.Skeleton = skeleton;
		component.Translations.resize(pose.size());
		component.Rotations.resize(pose.size());
		component.Scales.resize(pose.size());
		for (size_t joint = 0; joint < pose.size(); ++joint)
		{
			component.Translations[joint] = pose[joint].Translation;
			component.Rotations[joint] = pose[joint].Rotation;
			component.Scales[joint] = pose[joint].Scale;
		}
	}

	namespace
	{
		// The joint locals of the entity's animator now: its pose, or the rest pose while it has none.
		std::vector<JointPose> CurrentPose(Entity entity, const Skeleton& skeleton)
		{
			if (const PoseComponent* component = entity.TryGetComponent<PoseComponent>())
			{
				std::vector<JointPose> pose = ReadPose(*component, skeleton.GetJointCount());
				if (!pose.empty() && component->Skeleton == skeleton.GetHandle())
				{
					return pose;
				}
			}
			return skeleton.GetRestPose();
		}
	}

	Result<JointPose> GetJointLocal(World& world, Entity entity, uint32_t joint)
	{
		const Result<Ref<Skeleton>> skeleton = FindSkeleton(world, entity);
		if (!skeleton)
		{
			return skeleton.GetError();
		}
		if (joint >= (*skeleton)->GetJointCount())
		{
			return Error::Format("the skeleton has no joint {}", joint);
		}
		return CurrentPose(entity, **skeleton)[joint];
	}

	Result<glm::mat4> GetJointModel(World& world, Entity entity, uint32_t joint)
	{
		const Result<Ref<Skeleton>> skeleton = FindSkeleton(world, entity);
		if (!skeleton)
		{
			return skeleton.GetError();
		}
		if (joint >= (*skeleton)->GetJointCount())
		{
			return Error::Format("the skeleton has no joint {}", joint);
		}
		const std::vector<JointPose> pose = CurrentPose(entity, **skeleton);
		std::vector<glm::mat4> model(pose.size());
		ComputeModelMatrices(**skeleton, pose, model);
		return model[joint];
	}

	void ApplyOffset(const glm::mat4& parent, JointPose& local, const JointOverride& change)
	{
		const glm::mat3 axes(parent);
		const float determinant = glm::determinant(axes);
		if (!std::isfinite(determinant) || determinant == 0.0f)
		{
			return; // a parent without extent: nothing moves the joint
		}
		// No offset leaves the joint bit for bit as it is.
		glm::vec3 translation(0.0f);
		glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
		glm::vec3 scale(1.0f);
		if (change.Rotation && *change.Rotation != glm::quat(1.0f, 0.0f, 0.0f, 0.0f)
		    && DecomposeTransform(parent * local.GetMatrix(), translation, rotation, scale))
		{
			IKChain joint{ parent, { local } };
			SetJointWorldRotation(joint, 0, glm::mat3(1.0f), DMath::Normalize(*change.Rotation * rotation));
			local.Rotation = joint.Joints.front().Rotation;
		}
		if (change.Translation && *change.Translation != glm::vec3(0.0f))
		{
			local.Translation += glm::inverse(axes) * *change.Translation;
		}
	}

	void ApplyOverride(const Skeleton& skeleton, std::span<JointPose> pose, const JointOverride& change)
	{
		if (change.Joint >= pose.size())
		{
			return;
		}
		JointPose& local = pose[change.Joint];
		if (!change.ModelSpace && !change.Offset)
		{
			local.Translation = change.Translation.value_or(local.Translation);
			local.Rotation = change.Rotation.value_or(local.Rotation);
			local.Scale = change.Scale.value_or(local.Scale);
			return;
		}
		std::vector<glm::mat4> model(pose.size());
		ComputeModelMatrices(skeleton, pose, model);
		const int32_t parent = skeleton.GetJoints()[change.Joint].Parent;
		if (change.Offset)
		{
			ApplyOffset(parent >= 0 ? model[static_cast<size_t>(parent)] : glm::mat4(1.0f), local, change);
			return;
		}
		JointPose wanted;
		if (!DecomposeTransform(model[change.Joint], wanted.Translation, wanted.Rotation, wanted.Scale))
		{
			return;
		}
		wanted.Translation = change.Translation.value_or(wanted.Translation);
		wanted.Rotation = change.Rotation.value_or(wanted.Rotation);
		wanted.Scale = change.Scale.value_or(wanted.Scale);
		glm::mat4 matrix = wanted.GetMatrix();
		if (parent >= 0)
		{
			matrix = glm::inverse(model[static_cast<size_t>(parent)]) * matrix;
		}
		// A parent without extent (scale 0) has no local transform that gives the wanted one: nothing changes.
		JointPose result;
		if (DecomposeTransform(matrix, result.Translation, result.Rotation, result.Scale))
		{
			local = result;
		}
	}

	Result<void> OverrideJoint(World& world, Entity entity, const JointOverride& change)
	{
		const Result<Ref<Skeleton>> skeleton = FindSkeleton(world, entity);
		if (!skeleton)
		{
			return skeleton.GetError();
		}
		if (change.Joint >= (*skeleton)->GetJointCount())
		{
			return Error::Format("the skeleton has no joint {}", change.Joint);
		}
		const auto finite = [](const auto& value) {
			bool all = true;
			for (int i = 0; i < value.length(); ++i)
			{
				all = all && std::isfinite(value[i]);
			}
			return all;
		};
		if ((change.Translation && !finite(*change.Translation)) || (change.Rotation && !finite(*change.Rotation))
		    || (change.Scale && !finite(*change.Scale)))
		{
			return Error("a joint transform must be finite");
		}
		AnimationWorld& animation = *AnimationWorld::Find(world);
		PoseComponent* component = entity.TryGetComponent<PoseComponent>();
		if (world.IsTicking() && animation.AnimatedTick == world.GetTick() && component != nullptr)
		{
			std::vector<JointPose> pose = CurrentPose(entity, **skeleton);
			ApplyOverride(**skeleton, pose, change);
			WritePose(*component, (*skeleton)->GetHandle(), pose);
		}
		else
		{
			animation.GetState(entity.GetUUID()).Overrides.push_back(change);
		}
		return {};
	}
}
