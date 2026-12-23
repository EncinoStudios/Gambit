#include "gbpch.h"

#include "Gambit/Renderer/Internal/GltfRig.h"


#include <set>

namespace Gambit::Internal
{
	namespace
	{
		constexpr size_t MaxAccessorNumbers = 16'000'000;

		std::string_view NameOf(const char* name)
		{
			return name != nullptr ? std::string_view(name) : std::string_view();
		}

		bool IsFinite(const glm::mat4& matrix)
		{
			const float* values = glm::value_ptr(matrix);
			return std::all_of(values, values + 16, [](float value) { return std::isfinite(value); });
		}

		JointPose PoseOfMatrix(const glm::mat4& matrix)
		{
			JointPose pose;
			if (!DecomposeTransform(matrix, pose.Translation, pose.Rotation, pose.Scale))
			{
				pose.Translation = glm::vec3(matrix[3]);
				pose.Scale = glm::vec3(0.0f);
			}
			return pose;
		}
	}

	// `name`, or "<name> #<index>" (never empty) when it is empty or `taken` already.
	std::string UniqueName(std::set<std::string>& taken, std::string_view name, std::string_view what, size_t index)
	{
		std::string unique = name.empty() ? std::format("{} #{}", what, index) : std::string(name);
		while (!taken.insert(unique).second)
		{
			unique = std::format("{} #{}", unique, index);
		}
		return unique;
	}

	Result<std::vector<float>> ReadAccessor(const cgltf_accessor* accessor, size_t components)
	{
		if (accessor == nullptr)
		{
			return Error("an accessor is missing");
		}
		if (cgltf_num_components(accessor->type) != components)
		{
			return Error::Format(
				"an accessor has {} components, {} expected", cgltf_num_components(accessor->type), components);
		}
		if (accessor->count > MaxAccessorNumbers / components)
		{
			return Error::Format("an accessor has too many elements ({})", accessor->count);
		}
		std::vector<float> values(accessor->count * components);
		if (!values.empty() && cgltf_accessor_unpack_floats(accessor, values.data(), values.size()) != values.size())
		{
			return Error("an accessor cannot be read");
		}
		if (!std::ranges::all_of(values, [](float value) { return std::isfinite(value); }))
		{
			return Error("an accessor holds a number that is not finite");
		}
		return values;
	}

	GltfRig::GltfRig(const AssetLoadContext& context, const cgltf_data& data, std::vector<SceneNode> scene)
		: m_Context(context), m_Data(data), m_Scene(std::move(scene))
	{
		for (uint32_t index = 0; index < m_Scene.size(); ++index)
		{
			m_SceneOfNode.emplace(m_Scene[index].Gltf, index);
		}
	}

	void GltfRig::Warn(std::string message)
	{
		m_Context.Report.Warn("", std::move(message));
	}

	const SkinBinding* GltfRig::FindSkin(const cgltf_skin* skin) const
	{
		if (skin == nullptr)
		{
			return nullptr;
		}
		const auto found = m_Bindings.find(static_cast<size_t>(skin - m_Data.skins));
		return found != m_Bindings.end() ? &found->second : nullptr;
	}

	void GltfRig::FindAnimatedNodes()
	{
		m_Animated.assign(m_Scene.size(), false);
		for (const cgltf_animation& animation : std::span(m_Data.animations, m_Data.animations_count))
		{
			for (const cgltf_animation_channel& channel : std::span(animation.channels, animation.channels_count))
			{
				const auto found = m_SceneOfNode.find(channel.target_node);
				if (found != m_SceneOfNode.end() && channel.target_path != cgltf_animation_path_type_weights)
				{
					m_Animated[found->second] = true;
				}
			}
		}
	}

	std::optional<std::vector<uint32_t>> GltfRig::ReadJointNodes(size_t skin)
	{
		const cgltf_skin& gltfSkin = m_Data.skins[skin];
		if (gltfSkin.joints_count == 0 || gltfSkin.joints_count > std::numeric_limits<uint16_t>::max())
		{
			Warn(std::format("skin {} has {} joints; its meshes are not skinned", skin, gltfSkin.joints_count));
			return std::nullopt;
		}
		std::vector<uint32_t> joints;
		joints.reserve(gltfSkin.joints_count);
		for (const cgltf_node* joint : std::span(gltfSkin.joints, gltfSkin.joints_count))
		{
			const auto found = m_SceneOfNode.find(joint);
			if (found == m_SceneOfNode.end())
			{
				Warn(std::format("skin {} has a joint outside the scene; its meshes are not skinned", skin));
				return std::nullopt;
			}
			joints.push_back(found->second);
		}
		return joints;
	}

	void GltfRig::ComputeClosure(Group& group) const
	{
		const auto parentOf = [this](int32_t node) { return m_Scene[static_cast<size_t>(node)].Node.Parent; };
		// The deepest node above every joint: the lowest common ancestor of their parents. Scene indices are in
		// pre-order, so an ancestor has a smaller index than its descendants.
		int32_t anchor = parentOf(static_cast<int32_t>(group.Joints.front()));
		for (const uint32_t joint : group.Joints)
		{
			int32_t other = parentOf(static_cast<int32_t>(joint));
			while (other != anchor)
			{
				if (other > anchor)
				{
					other = parentOf(other);
				}
				else
				{
					anchor = parentOf(anchor);
				}
			}
		}
		// Joints are no entities, and a node that a clip moves above the joints belongs to the pose too (the armature
		// of a root motion): both are skeleton joints, and the entity is further up.
		while (anchor >= 0 && (m_IsJoint[static_cast<size_t>(anchor)] || m_Animated[static_cast<size_t>(anchor)]))
		{
			anchor = parentOf(anchor);
		}
		std::set<uint32_t> closure;
		for (const uint32_t joint : group.Joints)
		{
			for (int32_t node = static_cast<int32_t>(joint); node != anchor; node = parentOf(node))
			{
				if (!closure.insert(static_cast<uint32_t>(node)).second)
				{
					break;
				}
			}
		}
		group.Anchor = anchor;
		group.Closure.assign(closure.begin(), closure.end());
	}

	void GltfRig::GroupSkins(std::map<size_t, std::vector<uint32_t>> skins)
	{
		for (auto& [skin, joints] : skins)
		{
			Group group;
			group.Skins = { skin };
			group.Joints = joints;
			std::ranges::sort(group.Joints);
			group.Joints.erase(std::ranges::unique(group.Joints).begin(), group.Joints.end());
			ComputeClosure(group);
			m_Groups.push_back(std::move(group));
		}
		// Skins whose skeletons would share a node, or an entity, are one skeleton.
		const auto touches = [](const Group& a, const Group& b) {
			const auto contains = [](const Group& group, int32_t node) {
				return node >= 0 && std::ranges::binary_search(group.Closure, static_cast<uint32_t>(node));
			};
			return a.Anchor == b.Anchor || contains(a, b.Anchor) || contains(b, a.Anchor)
				|| std::ranges::any_of(
					   a.Closure, [&](uint32_t node) { return std::ranges::binary_search(b.Closure, node); });
		};
		for (bool merged = true; merged;)
		{
			merged = false;
			for (size_t a = 0; a < m_Groups.size() && !merged; ++a)
			{
				for (size_t b = a + 1; b < m_Groups.size() && !merged; ++b)
				{
					if (!touches(m_Groups[a], m_Groups[b]))
					{
						continue;
					}
					Group& into = m_Groups[a];
					Group& from = m_Groups[b];
					into.Skins.insert(into.Skins.end(), from.Skins.begin(), from.Skins.end());
					std::ranges::sort(into.Skins);
					into.Joints.insert(into.Joints.end(), from.Joints.begin(), from.Joints.end());
					std::ranges::sort(into.Joints);
					into.Joints.erase(std::ranges::unique(into.Joints).begin(), into.Joints.end());
					ComputeClosure(into);
					m_Groups.erase(m_Groups.begin() + static_cast<std::ptrdiff_t>(b));
					merged = true;
				}
			}
		}
	}

	Result<void> GltfRig::Build()
	{
		FindAnimatedNodes();
		std::map<size_t, std::vector<uint32_t>> skins; // of the nodes that draw a mesh with them
		for (const SceneNode& node : m_Scene)
		{
			if (node.Gltf->mesh == nullptr || node.Gltf->skin == nullptr)
			{
				continue;
			}
			const auto skin = static_cast<size_t>(node.Gltf->skin - m_Data.skins);
			if (!skins.contains(skin))
			{
				if (std::optional<std::vector<uint32_t>> joints = ReadJointNodes(skin))
				{
					skins.emplace(skin, std::move(*joints));
				}
			}
		}
		m_IsJoint.assign(m_Scene.size(), false);
		for (const auto& [skin, joints] : skins)
		{
			for (const uint32_t joint : joints)
			{
				m_IsJoint[joint] = true;
			}
		}
		GroupSkins(std::move(skins));
		return BuildSkeletons();
	}

	Result<void> GltfRig::BuildSkeletons()
	{
		std::vector<std::string> skinNames;
		std::set<std::string> takenKeys;
		for (size_t index = 0; index < m_Data.skins_count; ++index)
		{
			skinNames.push_back(UniqueName(takenKeys, NameOf(m_Data.skins[index].name), "", index));
		}
		for (Group& group : m_Groups)
		{
			if (group.Closure.size() > Skeleton::MaxJoints)
			{
				Warn(std::format(
					"a skeleton of skin {} has {} joints, more than {}; its meshes are not skinned",
					group.Skins.front(), group.Closure.size(), Skeleton::MaxJoints));
				group.Closure.clear();
				continue;
			}
			std::vector<SkeletonJoint> joints;
			std::set<std::string> names;
			for (const uint32_t node : group.Closure)
			{
				const ModelNode& source = m_Scene[node].Node;
				SkeletonJoint joint;
				const size_t gltfIndex = static_cast<size_t>(m_Scene[node].Gltf - m_Data.nodes);
				joint.Name = UniqueName(names, source.Name, "Joint", gltfIndex);
				if (joint.Name != source.Name)
				{
					Warn(std::format("two joints are named '{}'; one is '{}' here", source.Name, joint.Name));
				}
				const auto parent = group.IndexOfNode.find(static_cast<uint32_t>(source.Parent));
				joint.Parent =
					source.Parent >= 0 && parent != group.IndexOfNode.end() ? static_cast<int32_t>(parent->second) : -1;
				joint.Rest = { source.Translation, source.Rotation, source.Scale };
				group.IndexOfNode.emplace(node, static_cast<uint16_t>(joints.size()));
				joints.push_back(std::move(joint));
			}

			std::vector<bool> bound(joints.size(), false);
			for (const size_t skin : group.Skins)
			{
				const cgltf_skin& gltfSkin = m_Data.skins[skin];
				std::vector<glm::mat4> matrices(gltfSkin.joints_count, glm::mat4(1.0f));
				if (gltfSkin.inverse_bind_matrices != nullptr)
				{
					const Result<std::vector<float>> values = ReadAccessor(gltfSkin.inverse_bind_matrices, 16);
					if (!values || values->size() < gltfSkin.joints_count * 16)
					{
						return Error::Format(
							"skin {}: inverse bind matrices: {}", skin,
							values ? std::string("fewer than joints") : values.GetError().Message);
					}
					for (size_t index = 0; index < matrices.size(); ++index)
					{
						matrices[index] = glm::make_mat4(values->data() + index * 16);
						if (!IsFinite(matrices[index]))
						{
							return Error::Format("skin {}: an inverse bind matrix is not finite", skin);
						}
					}
				}
				SkinBinding binding;
				binding.InverseBind.assign(joints.size(), glm::mat4(1.0f));
				std::vector<bool> used(joints.size(), false);
				for (size_t index = 0; index < gltfSkin.joints_count; ++index)
				{
					const uint16_t joint = group.IndexOfNode.at(m_SceneOfNode.at(gltfSkin.joints[index]));
					binding.Joints.push_back(joint);
					if (used[joint] && binding.InverseBind[joint] != matrices[index])
					{
						Warn(std::format(
							"skin {} lists joint '{}' twice with different inverse bind matrices", skin,
							joints[joint].Name));
					}
					used[joint] = true;
					binding.InverseBind[joint] = matrices[index];
					if (!bound[joint])
					{
						bound[joint] = true;
						joints[joint].InverseBind = matrices[index];
					}
				}
				m_Bindings.emplace(skin, std::move(binding));
			}

			uint32_t rootMotion = 0;
			for (uint32_t index = 0; index < group.Closure.size(); ++index)
			{
				if (m_IsJoint[group.Closure[index]])
				{
					rootMotion = index;
					break;
				}
			}
			group.Handle = m_Context.SubAssets.Acquire(
				std::format("Skeleton/{}", skinNames[group.Skins.front()]), AssetType::Skeleton);
			group.Asset = CreateRef<Skeleton>(std::move(joints), rootMotion);
			for (const size_t skin : group.Skins)
			{
				m_Bindings.at(skin).Skeleton = group.Handle;
			}
		}
		std::erase_if(m_Groups, [](const Group& group) { return group.Closure.empty(); });
		return {};
	}

	// ---- Layout ----

	uint32_t GltfRig::AddOutput(ModelNode node, int32_t parent)
	{
		const auto index = static_cast<uint32_t>(m_Outputs.size());
		node.Parent = parent;
		node.Children.clear();
		m_Outputs.push_back({ std::move(node), {} });
		(parent < 0 ? m_OutputRoots : m_Outputs[static_cast<size_t>(parent)].Children).push_back(index);
		return index;
	}

	int32_t GltfRig::GetAnimator(int32_t outputNode, AssetHandle skeleton)
	{
		const auto found = std::ranges::find(m_Animators, outputNode, &ModelAnimator::Node);
		if (found != m_Animators.end())
		{
			if (skeleton.IsValid())
			{
				found->Skeleton = skeleton;
			}
			return static_cast<int32_t>(found - m_Animators.begin());
		}
		m_Animators.push_back({ outputNode, skeleton, {} });
		return static_cast<int32_t>(m_Animators.size() - 1);
	}

	uint32_t GltfRig::GetHolder(size_t groupIndex, uint16_t joint)
	{
		const auto [found, added] = m_Holders.try_emplace({ groupIndex, joint }, 0);
		if (!added)
		{
			return found->second;
		}
		const Group& group = m_Groups[groupIndex];
		const std::vector<SkeletonJoint>& joints = group.Asset->GetJoints();
		std::vector<glm::mat4> model(joints.size());
		ComputeModelMatrices(*group.Asset, group.Asset->GetRestPose(), model);
		const JointPose rest = PoseOfMatrix(model[joint]);
		ModelNode holder;
		holder.Name = joints[joint].Name;
		holder.Translation = rest.Translation;
		holder.Rotation = rest.Rotation;
		holder.Scale = rest.Scale;
		const int32_t anchor = group.Anchor >= 0 ? m_OutputOfScene[static_cast<size_t>(group.Anchor)] : -1;
		holder.AttachJoint = holder.Name;
		holder.AttachAnimator = GetAnimator(anchor, group.Handle);
		found->second = AddOutput(std::move(holder), anchor);
		return found->second;
	}

	void GltfRig::EmitNode(uint32_t scene, int32_t parent, const std::vector<AssetHandle>& meshOfNode)
	{
		const SceneNode& source = m_Scene[scene];
		ModelNode node = source.Node;
		node.Mesh = meshOfNode[scene];
		int32_t childParent = 0;
		std::optional<std::pair<size_t, uint16_t>> joint;
		for (size_t group = 0; group < m_Groups.size(); ++group)
		{
			if (const auto found = m_Groups[group].IndexOfNode.find(scene); found != m_Groups[group].IndexOfNode.end())
			{
				joint = { group, found->second };
			}
		}
		const bool hasContent = node.Mesh.IsValid() || node.Camera.has_value() || node.DirectionalLight.has_value()
			|| node.PointLight.has_value() || node.SpotLight.has_value();
		int32_t skinnedBy = -1;
		if (node.Mesh.IsValid() && FindSkin(source.Gltf->skin) != nullptr)
		{
			const AssetHandle skeleton = FindSkin(source.Gltf->skin)->Skeleton;
			const auto group = std::ranges::find(m_Groups, skeleton, &Group::Handle);
			// The anchor is above every joint, and the skinned mesh need not be below it: the animator is made when the
			// layout is complete (Node holds the scene index until then).
			skinnedBy = static_cast<int32_t>(group - m_Groups.begin());
		}
		node.Skin = skinnedBy;
		if (joint.has_value())
		{
			childParent = -2; // decided per child: joints stand for themselves, others hang at the holder
			if (hasContent)
			{
				node.Translation = glm::vec3(0.0f);
				node.Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
				node.Scale = glm::vec3(1.0f);
				const uint32_t holder = GetHolder(joint->first, joint->second);
				m_OutputOfScene[scene] = static_cast<int32_t>(AddOutput(std::move(node), static_cast<int32_t>(holder)));
			}
		}
		else
		{
			m_OutputOfScene[scene] = static_cast<int32_t>(AddOutput(std::move(node), parent));
			childParent = m_OutputOfScene[scene];
		}
		for (const uint32_t child : source.Node.Children)
		{
			int32_t to = childParent;
			if (joint.has_value())
			{
				const bool childIsJoint = std::ranges::any_of(
					m_Groups, [&](const Group& group) { return group.IndexOfNode.contains(child); });
				to = childIsJoint ? -1 : static_cast<int32_t>(GetHolder(joint->first, joint->second));
			}
			EmitNode(child, to, meshOfNode);
		}
	}

	Result<RigLayout> GltfRig::BuildLayout(const std::vector<AssetHandle>& meshOfNode)
	{
		GB_CORE_ASSERT(meshOfNode.size() == m_Scene.size(), "one mesh handle per scene node");
		for (uint32_t index = 0; index < m_Scene.size(); ++index)
		{
			if (m_Scene[index].Node.Parent >= 0)
			{
				m_Scene[static_cast<size_t>(m_Scene[index].Node.Parent)].Node.Children.push_back(index);
			}
		}
		m_OutputOfScene.assign(m_Scene.size(), -1);
		for (uint32_t index = 0; index < m_Scene.size(); ++index)
		{
			if (m_Scene[index].Node.Parent < 0)
			{
				EmitNode(index, -1, meshOfNode);
			}
		}
		std::vector<int32_t> animatorOfGroup;
		for (const Group& group : m_Groups)
		{
			const int32_t anchor = group.Anchor >= 0 ? m_OutputOfScene[static_cast<size_t>(group.Anchor)] : -1;
			animatorOfGroup.push_back(GetAnimator(anchor, group.Handle));
		}
		for (Output& output : m_Outputs)
		{
			if (output.Node.Skin >= 0)
			{
				output.Node.Skin = animatorOfGroup[static_cast<size_t>(output.Node.Skin)];
			}
		}

		RigLayout layout;
		for (const Group& group : m_Groups)
		{
			layout.Skeletons.push_back({ group.Handle, group.Asset });
		}
		if (Result<void> clips = ImportClips(layout); !clips)
		{
			return clips.GetError();
		}

		// Flattened into hierarchy pre-order.
		std::vector<int32_t> indexOfOutput(m_Outputs.size(), -1);
		std::vector<uint32_t> pending(m_OutputRoots.rbegin(), m_OutputRoots.rend());
		while (!pending.empty())
		{
			const uint32_t output = pending.back();
			pending.pop_back();
			indexOfOutput[output] = static_cast<int32_t>(layout.Nodes.size());
			ModelNode node = m_Outputs[output].Node;
			const glm::mat4 local = ComposeTransform(node.Translation, node.Rotation, node.Scale);
			if (node.Parent >= 0)
			{
				node.Parent = indexOfOutput[static_cast<size_t>(node.Parent)];
				ModelNode& parent = layout.Nodes[static_cast<size_t>(node.Parent)];
				parent.Children.push_back(static_cast<uint32_t>(layout.Nodes.size()));
				node.ModelTransform = parent.ModelTransform * local;
			}
			else
			{
				node.ModelTransform = local;
			}
			layout.Nodes.push_back(std::move(node));
			const std::vector<uint32_t>& children = m_Outputs[output].Children;
			pending.insert(pending.end(), children.rbegin(), children.rend());
		}
		for (ModelAnimator& animator : m_Animators)
		{
			if (animator.Node >= 0)
			{
				animator.Node = indexOfOutput[static_cast<size_t>(animator.Node)];
			}
		}
		layout.Animators = std::move(m_Animators);
		return layout;
	}
}
