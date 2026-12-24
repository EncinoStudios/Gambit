#include "gbpch.h"

#include "Gambit/Renderer/ModelUtils.h"

#include "Gambit/Animation/Components/AnimationComponents.h"
#include "Gambit/Animation/Skeleton.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Renderer/MeshUtils.h"

namespace Gambit::ModelUtils
{
	namespace
	{
		std::string DefaultName(const Model& model)
		{
			const std::string& path = model.GetPath();
			const size_t slash = path.find_last_of('/');
			std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
			const size_t dot = name.find_last_of('.');
			if (dot != std::string::npos && dot != 0)
			{
				name.resize(dot);
			}
			return name.empty() ? std::string("Model") : name;
		}
	}

	Result<Entity> Instantiate(
		World& world, const Model& model, Entity parent, const std::optional<TransformComponent>& transform,
		std::string_view name, const InstantiateOptions& options)
	{
		if (options.Ids == UUIDMode::Keep)
		{
			return Error("a model has no entity UUIDs to keep: instantiate it with FromWorld or Random");
		}
		if (parent.GetWorld() != nullptr && (parent.GetWorld() != &world || !parent.IsValid()))
		{
			return Error("the parent entity does not exist in this world");
		}
		if (model.GetNodes().size() >= world.GetFreeEntityCount())
		{
			return Error::Format(
				"the world is full: the {} nodes of the model and their root do not fit (it can hold {} entities)",
				model.GetNodes().size(), world.GetEntityLimit());
		}
		const auto create = [&](std::string_view entityName) {
			return options.Ids == UUIDMode::Random ? world.CreateEntityWithUUID(UUID::Generate(), entityName)
												   : world.CreateEntity(entityName);
		};

		const std::string rootName = name.empty() ? DefaultName(model) : std::string(name);
		Entity root = create(rootName);
		root.AddComponent<TransformComponent>(transform.value_or(TransformComponent{}));
		if (parent)
		{
			if (Result<void> attached = world.SetParent(root, parent); !attached)
			{
				world.DestroyEntity(root);
				return attached.GetError();
			}
		}

		const std::vector<ModelNode>& nodes = model.GetNodes();
		std::vector<Entity> entities(nodes.size());
		for (size_t index = 0; index < nodes.size(); ++index)
		{
			const ModelNode& node = nodes[index];
			Entity entity = create(node.Name);
			entities[index] = entity;
			entity.AddComponent<TransformComponent>(node.Translation, node.Rotation, node.Scale);
			if (node.Mesh.IsValid())
			{
				MeshRendererComponent renderer;
				renderer.Mesh = node.Mesh;
				entity.AddComponent<MeshRendererComponent>(renderer);
				if (!node.MorphWeights.empty())
				{
					entity.AddComponent<MorphWeightsComponent>(node.MorphWeights);
				}
			}
			if (node.Camera.has_value())
			{
				entity.AddComponent<CameraComponent>(*node.Camera);
			}
			if (node.DirectionalLight.has_value())
			{
				entity.AddComponent<DirectionalLightComponent>(*node.DirectionalLight);
			}
			if (node.PointLight.has_value())
			{
				entity.AddComponent<PointLightComponent>(*node.PointLight);
			}
			if (node.SpotLight.has_value())
			{
				entity.AddComponent<SpotLightComponent>(*node.SpotLight);
			}
			if (node.MeshCollider.has_value())
			{
				entity.AddComponent<MeshColliderComponent>(*node.MeshCollider);
			}
			if (node.HullCollider.has_value())
			{
				entity.AddComponent<ConvexHullColliderComponent>(*node.HullCollider);
			}
			if (node.BoxCollider.has_value())
			{
				entity.AddComponent<BoxColliderComponent>(*node.BoxCollider);
			}
			if (node.SphereCollider.has_value())
			{
				entity.AddComponent<SphereColliderComponent>(*node.SphereCollider);
			}
			if (node.CapsuleCollider.has_value())
			{
				entity.AddComponent<CapsuleColliderComponent>(*node.CapsuleCollider);
			}
			const Entity nodeParent = node.Parent >= 0 ? entities[static_cast<size_t>(node.Parent)] : root;
			const Result<void> attached = world.SetParent(entity, nodeParent);
			GB_CORE_VERIFY(
				attached.HasValue(), "a new model entity cannot be attached: {}", attached.GetError().Message);
		}

		// The animation components, which refer to entities (D-116).
		const auto entityOfAnimator = [&](int32_t animator) {
			const int32_t node = model.GetAnimators()[static_cast<size_t>(animator)].Node;
			return node >= 0 ? entities[static_cast<size_t>(node)] : root;
		};
		for (size_t index = 0; index < model.GetAnimators().size(); ++index)
		{
			const ModelAnimator& source = model.GetAnimators()[index];
			AnimatorComponent animator;
			animator.Skeleton = source.Skeleton;
			animator.Clips = source.Clips;
			animator.Layers.emplace_back().Name = "Base";
			entityOfAnimator(static_cast<int32_t>(index)).AddComponent<AnimatorComponent>(std::move(animator));
		}
		for (size_t index = 0; index < nodes.size(); ++index)
		{
			const ModelNode& node = nodes[index];
			if (node.Skin >= 0)
			{
				entities[index].AddComponent<SkinnedMeshComponent>(entityOfAnimator(node.Skin).GetUUID());
			}
			if (!node.AttachJoint.empty())
			{
				BoneAttachmentComponent attachment;
				attachment.Animator = entityOfAnimator(node.AttachAnimator).GetUUID();
				attachment.Joint = node.AttachJoint;
				entities[index].AddComponent<BoneAttachmentComponent>(std::move(attachment));
			}
		}
		return root;
	}

	AABB ComputeBounds(AssetManager& assets, const Model& model)
	{
		AABB bounds;
		for (const ModelNode& node : model.GetNodes())
		{
			const Ref<MeshSource> mesh = node.Mesh.IsValid() ? assets.GetAsset<MeshSource>(node.Mesh) : nullptr;
			if (mesh == nullptr)
			{
				continue;
			}
			AABB moved{ glm::vec3(0.0f), glm::vec3(0.0f) };
			const std::vector<float> weights =
				MeshUtils::ResolveMorphWeights(mesh->GetData().MorphWeights, node.MorphWeights);
			for (size_t target = 0; target < weights.size(); ++target)
			{
				MeshUtils::AddMorphOffset(moved, mesh->GetMorphs()[target].Bounds, weights[target]);
			}
			const std::optional<MeshSkin>& skin = mesh->GetData().Skin;
			const Ref<Skeleton> skeleton = node.Skin >= 0 && skin ? assets.GetAsset<Skeleton>(skin->Skeleton) : nullptr;
			if (skeleton == nullptr || skeleton->GetJointCount() != skin->InverseBind.size())
			{
				const AABB local{ mesh->GetBounds().Min + moved.Min, mesh->GetBounds().Max + moved.Max };
				bounds.Expand(local.Transformed(node.ModelTransform));
				continue;
			}
			std::vector<glm::mat4> joints(skeleton->GetJointCount());
			ComputeModelMatrices(*skeleton, skeleton->GetRestPose(), joints);
			for (size_t joint = 0; joint < joints.size(); ++joint)
			{
				joints[joint] = joints[joint] * skin->InverseBind[joint];
			}
			// Skinned vertices are in the space of the animator, not of the node (D-116).
			const int32_t anchor = model.GetAnimators()[static_cast<size_t>(node.Skin)].Node;
			const AABB posed = MeshUtils::ComputePosedBounds(*skin, joints, moved);
			bounds.Expand(
				anchor >= 0 ? posed.Transformed(model.GetNodes()[static_cast<size_t>(anchor)].ModelTransform) : posed);
		}
		return bounds;
	}
}
