#include "gbpch.h"

#include "Gambit/Animation/Internal/BoneAttachmentSystem.h"

#include "Gambit/Animation/AnimationControl.h"
#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/Math.h"

#include <algorithm>
#include <functional>
#include <map>

namespace Gambit::Internal
{
	namespace
	{
		// Calls `place` for every active attachment whose joint exists, with its animator and its transform relative to
		// that. Parents come before children, so that an attachment below another one sees where that is now.
		void ForEachAttachment(
			World& world, const std::function<void(Entity attached, Entity animator, const glm::mat4& matrix)>& place)
		{
			AnimationWorld& animation = *AnimationWorld::Find(world);
			entt::registry& registry = world.GetRegistry();
			std::vector<std::tuple<size_t, UUID, entt::entity>> attached;
			for (const entt::entity handle : world.View<BoneAttachmentComponent>())
			{
				size_t depth = 0;
				for (Entity parent = world.GetParent(Entity(handle, &world)); parent; parent = world.GetParent(parent))
				{
					++depth;
				}
				attached.emplace_back(depth, registry.get<IDComponent>(handle).ID, handle);
			}
			std::ranges::sort(attached);

			std::map<UUID, std::vector<glm::mat4>> poses; // model matrices per animator
			for (const auto& [depth, id, handle] : attached)
			{
				const Entity entity(handle, &world);
				const BoneAttachmentComponent& attachment = registry.get<BoneAttachmentComponent>(handle);
				if (attachment.Joint.empty() && !attachment.Animator.IsValid())
				{
					continue; // not filled in yet
				}
				const Entity animator = world.TryGetEntity(attachment.Animator);
				const Result<Ref<Skeleton>> skeleton = FindSkeleton(world, animator);
				const std::optional<uint32_t> joint =
					skeleton ? (*skeleton)->FindJoint(attachment.Joint) : std::nullopt;
				if (!joint)
				{
					animation.Report(std::format(
						"entity '{}' ({}): its BoneAttachment finds no joint '{}' of an animator", entity.GetName(),
						id.ToString(), attachment.Joint));
					continue;
				}
				auto found = poses.find(attachment.Animator);
				if (found == poses.end())
				{
					const PoseComponent* component = animator.TryGetComponent<PoseComponent>();
					std::vector<JointPose> pose = component != nullptr
						? ReadPose(*component, (*skeleton)->GetJointCount())
						: std::vector<JointPose>();
					if (pose.empty())
					{
						pose = (*skeleton)->GetRestPose();
					}
					std::vector<glm::mat4> model(pose.size());
					ComputeModelMatrices(**skeleton, pose, model);
					found = poses.emplace(attachment.Animator, std::move(model)).first;
				}
				place(
					entity, animator,
					found->second[*joint]
						* ComposeTransform(attachment.Translation, attachment.Rotation, attachment.Scale));
			}
		}
	}

	void BoneAttachmentSystem::OnUpdate(World& world, TimeStep timeStep)
	{
		static_cast<void>(timeStep);
		ForEachAttachment(world, [&world](Entity entity, Entity animator, const glm::mat4& matrix) {
			glm::mat4 local = matrix;
			if (const Entity parent = world.GetParent(entity); parent != animator)
			{
				local = world.ComputeWorldTransform(animator) * local;
				if (parent)
				{
					local = glm::inverse(world.ComputeWorldTransform(parent)) * local;
				}
			}
			TransformComponent transform;
			// Shear is lost; a joint or parent without extent leaves the entity where it is.
			if (DecomposeTransform(local, transform.Translation, transform.Rotation, transform.Scale))
			{
				world.GetRegistry().emplace_or_replace<TransformComponent>(entity.GetHandle(), transform);
			}
		});
	}

	void BoneAttachmentPreviewSystem::OnUpdate(World& world, TimeStep timeStep)
	{
		static_cast<void>(timeStep);
		if (!AnimationWorld::Find(world)->Previewing)
		{
			return;
		}
		ForEachAttachment(world, [&world](Entity entity, Entity animator, const glm::mat4& matrix) {
			entt::registry& registry = world.GetRegistry();
			const auto* origin = registry.try_get<WorldTransformComponent>(animator.GetHandle());
			const glm::mat4 placed = (origin != nullptr ? origin->Matrix : glm::mat4(1.0f)) * matrix;
			std::vector<std::pair<Entity, glm::mat4>> pending{ { entity, placed } };
			while (!pending.empty())
			{
				const auto [moved, transform] = pending.back();
				pending.pop_back();
				if (auto* own = registry.try_get<WorldTransformComponent>(moved.GetHandle()))
				{
					own->Matrix = transform;
				}
				for (const Entity child : world.GetChildren(moved))
				{
					const TransformComponent* local = child.TryGetComponent<TransformComponent>();
					pending.emplace_back(child, local != nullptr ? transform * local->GetMatrix() : transform);
				}
			}
		});
	}
}
