#pragma once

#include "Gambit/Animation/Skeleton.h"
#include "Gambit/Asset/IAssetImporter.h"
#include "Gambit/Renderer/Internal/GltfBudget.h"
#include "Gambit/Renderer/Model.h"

#include <cgltf.h>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// The glTF importer's skins, animations and prefab layout (T14, D-116).

namespace Gambit::Internal
{
	// A node of the imported scene, in hierarchy pre-order, with what hangs at it.
	struct SceneNode
	{
		const cgltf_node* Gltf = nullptr;
		ModelNode Node; // Parent indexes the list of scene nodes; Children stays empty
	};

	// How the meshes of one glTF skin are bound.
	struct SkinBinding
	{
		AssetHandle Skeleton;
		int32_t Group = -1;                 // the skeleton's index in GltfRig
		std::vector<uint16_t> Joints;       // glTF's skin joint index -> skeleton joint index
		std::vector<glm::mat4> InverseBind; // per skeleton joint
	};

	struct RigLayout
	{
		std::vector<ModelNode> Nodes;
		std::vector<ModelAnimator> Animators; // with their clips
		std::vector<SubAssetRef> Skeletons;
		std::vector<SubAssetRef> Clips;
	};

	// Turns the skins and animations of a parsed glTF document into skeletons, clips and the entity layout. `scene`
	// holds the nodes of the imported scene. Construction groups the skins into skeletons; then ask for the bindings of
	// the meshes' skins, then build the layout once. Bad skins are warned about and left out (their meshes stay
	// rigid); corrupt numbers are an error.
	class GltfRig
	{
	public:
		GltfRig(
			const AssetLoadContext& context, const cgltf_data& data, GltfBudget& budget, std::vector<SceneNode> scene);

		[[nodiscard]] Result<void> Build();

		// The binding of a skin; null for a skin that is not used or cannot be.
		[[nodiscard]] const SkinBinding* FindSkin(const cgltf_skin* skin) const;
		[[nodiscard]] const std::vector<SceneNode>& GetScene() const noexcept { return m_Scene; }

		// The layout with the mesh handles that `meshOfNode` has chosen for the scene nodes. Called once, after Build.
		[[nodiscard]] Result<RigLayout> BuildLayout(const std::vector<AssetHandle>& meshOfNode);

	private:
		// The skins that share one skeleton.
		struct Group
		{
			std::vector<size_t> Skins;     // glTF skin indices, in order
			std::vector<uint32_t> Closure; // scene nodes that become skeleton joints, in pre-order
			int32_t Anchor = -1;           // scene node the joints are relative to (P of D-116); -1: the root
			AssetHandle Handle;
			Ref<Skeleton> Asset;
			std::vector<glm::mat4> RestModel; // the rest pose of the joints relative to the anchor
		};

		// The skeleton joint a scene node has become; no group for nodes that are entities.
		struct JointOfNode
		{
			int32_t Group = -1;
			uint16_t Joint = 0;
		};

		struct Output
		{
			ModelNode Node;
			std::vector<uint32_t> Children; // outputs
		};

		void Warn(std::string message);
		void FindAnimatedNodes();
		[[nodiscard]] std::optional<std::vector<uint32_t>> ReadJointNodes(size_t skin);
		void GroupSkins(const std::map<size_t, std::vector<uint32_t>>& skins);
		[[nodiscard]] Result<void> BuildSkeletons();

		[[nodiscard]] uint32_t AddOutput(ModelNode node, int32_t parent);
		void EmitNode(uint32_t scene, AssetHandle mesh);
		[[nodiscard]] uint32_t GetHolder(const JointOfNode& joint);
		[[nodiscard]] int32_t GetAnimator(int32_t outputNode, AssetHandle skeleton);
		// What a clip that moves the entity `output` belongs to (an animator above it, else a new one at the root) and
		// the names of the entities from there to it. `unique` turns false when a name on the way is not the first of
		// its kind, which is the one that an animator finds.
		[[nodiscard]] Result<int32_t> FindPath(int32_t output, std::vector<std::string>& path, bool& unique);
		[[nodiscard]] Result<void> ImportClips(RigLayout& layout);

		const AssetLoadContext& m_Context;
		const cgltf_data& m_Data;
		GltfBudget& m_Budget;
		std::vector<SceneNode> m_Scene;
		std::map<const cgltf_node*, uint32_t> m_SceneOfNode; // lookups only
		std::vector<bool> m_Animated;                        // per scene node: a clip moves it
		std::vector<bool> m_IsJoint;                         // per scene node: a joint of a used skin
		std::vector<Group> m_Groups;
		std::vector<JointOfNode> m_JointOfNode;   // per scene node
		std::map<size_t, SkinBinding> m_Bindings; // by glTF skin index

		std::vector<Output> m_Outputs;
		std::vector<uint32_t> m_OutputRoots;
		std::vector<int32_t> m_OutputOfScene;          // the entity of a scene node; -1 for joints
		std::vector<bool> m_IsFirstOfName;             // per output: the first of its siblings with its name
		std::vector<ModelAnimator> m_Animators;        // Node indexes m_Outputs until the layout is flattened
		std::map<int32_t, int32_t> m_AnimatorOfOutput; // -1: the root
		std::map<std::pair<int32_t, uint16_t>, uint32_t> m_Holders; // (group, joint) -> output
	};

	// `name`, or "<name> #<index>" (never empty) when it is empty or `taken` already; adds it to `taken`.
	[[nodiscard]] std::string
	UniqueName(std::set<std::string>& taken, std::string_view name, std::string_view what, size_t index);

	// Reads an accessor as floats (normalized integers converted, sparse ones resolved): `components` per element.
	// Fails for another shape, numbers that are not finite or when the budget is spent.
	[[nodiscard]] Result<std::vector<float>>
	ReadAccessor(const cgltf_accessor* accessor, size_t components, GltfBudget& budget);
}
