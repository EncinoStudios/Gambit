#pragma once

#include "Gambit/Asset/Asset.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Physics/Components/PhysicsComponents.h"
#include "Gambit/Renderer/Components/RenderComponents.h"
#include "Gambit/Serialization/Json.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Gambit
{
	class TypeRegistry;

	// How a model file is imported: the ImportSettings of its .meta file, the reflected struct "ModelImportSettings"
	// (D-142).
	struct ModelImportSettings
	{
		bool ImportColliders = true; // nodes named ..._COL and the like become colliders and are not drawn
		bool ImportLights = false;   // KHR_lights_punctual; exporters add those of their default scene
		bool ImportCameras = false;  // never the primary one

		friend bool operator==(const ModelImportSettings&, const ModelImportSettings&) = default;
	};

	// The import settings of a .meta file (missing members take their defaults, unknown ones are warnings).
	[[nodiscard]] Result<ModelImportSettings>
	ParseModelImportSettings(const TypeRegistry& types, const Json& settings, LoadReport& report);

	// Registers the struct "ModelImportSettings".
	void RegisterModelTypes(TypeRegistry& registry);

	// One node of a model's hierarchy: a transform relative to its parent and what hangs at it.
	struct ModelNode
	{
		std::string Name;
		int32_t Parent = -1; // index in Model::GetNodes(), -1 for roots
		std::vector<uint32_t> Children;
		glm::vec3 Translation{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		glm::vec3 Scale{ 1.0f };
		glm::mat4 ModelTransform{ 1.0f }; // node to model space (the product of the local transforms from the root)
		AssetHandle Mesh;                 // a Mesh sub-asset; null for nodes without a mesh
		// The morph weights the node starts with, one per target of its mesh (D-140); empty for meshes without targets.
		std::vector<float> MorphWeights;
		std::optional<CameraComponent> Camera;
		std::optional<DirectionalLightComponent> DirectionalLight;
		std::optional<PointLightComponent> PointLight;
		std::optional<SpotLightComponent> SpotLight;
		// Colliders by name (D-142): a node has at most one, and then no Mesh.
		std::optional<MeshColliderComponent> MeshCollider;
		std::optional<ConvexHullColliderComponent> HullCollider;
		std::optional<BoxColliderComponent> BoxCollider;
		std::optional<SphereColliderComponent> SphereCollider;
		std::optional<CapsuleColliderComponent> CapsuleCollider;
		// A skinned mesh (D-116): the index in Model::GetAnimators() of the animator whose space its vertices are in
		// (the node's own transform does not move them); -1 for everything else.
		int32_t Skin = -1;
		// A holder of what hangs at a joint (joints are no entities): it follows the joint AttachJoint of the skeleton
		// of animator AttachAnimator. Empty for all other nodes. Its transform is the joint's rest pose.
		std::string AttachJoint;
		int32_t AttachAnimator = -1;
	};

	// An entity of the model that gets an Animator (D-116): the one a skeleton's joints are relative to, or the model's
	// root for clips that move entities outside every skeleton.
	struct ModelAnimator
	{
		int32_t Node = -1;              // index in Model::GetNodes(); -1: the root entity above the nodes
		AssetHandle Skeleton;           // null without joints
		std::vector<AssetHandle> Clips; // the clips that move this animator's joints or entities
	};

	// A model asset (a glTF file, D-038): the node hierarchy of its scene with its meshes, materials and textures as
	// sub-assets, which have handles of their own. ModelUtils::Instantiate turns it into entities; a MeshRenderer may
	// also draw it whole.
	class Model final : public Asset
	{
	public:
		static constexpr AssetType StaticType = AssetType::Model;

		// `nodes` are in hierarchy pre-order (a parent before its children) with consistent Parent and Children
		// indices; `subAssets` holds every mesh, material and texture of the model (verified).
		Model(
			std::vector<ModelNode> nodes, std::vector<SubAssetRef> subAssets,
			std::vector<ModelAnimator> animators = {});

		[[nodiscard]] AssetType GetType() const noexcept override { return StaticType; }
		[[nodiscard]] std::vector<SubAssetRef> GetSubAssets() const override { return m_SubAssets; }

		[[nodiscard]] const std::vector<ModelNode>& GetNodes() const noexcept { return m_Nodes; }
		[[nodiscard]] const std::vector<ModelAnimator>& GetAnimators() const noexcept { return m_Animators; }
		// The indices of the root nodes, in order.
		[[nodiscard]] const std::vector<uint32_t>& GetRoots() const noexcept { return m_Roots; }
		// The handles of the sub-assets of one type, in the order the model lists them.
		[[nodiscard]] std::vector<AssetHandle> GetSubAssetHandles(AssetType type) const;

	private:
		std::vector<ModelNode> m_Nodes;
		std::vector<uint32_t> m_Roots;
		std::vector<SubAssetRef> m_SubAssets;
		std::vector<ModelAnimator> m_Animators;
	};
}
