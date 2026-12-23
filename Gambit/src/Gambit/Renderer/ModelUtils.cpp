#include "gbpch.h"

#include "Gambit/Renderer/ModelUtils.h"

#include "Gambit/Animation/Components/AnimationComponents.h"
#include "Gambit/ECS/World.h"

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
		if (world.GetScheduler().IsRunning())
		{
			return Error("models cannot be instantiated while the world's systems run; use the command buffer");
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
}
