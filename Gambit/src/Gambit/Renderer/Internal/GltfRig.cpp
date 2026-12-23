#include "gbpch.h"

#include "Gambit/Renderer/Internal/GltfRig.h"

#include <set>

namespace Gambit::Internal
{
	namespace
	{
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

	Result<std::vector<float>> ReadAccessor(const cgltf_accessor* accessor, size_t components, GltfBudget& budget)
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
		if (Result<void> spent = budget.Spend(accessor->count, components * sizeof(float)); !spent)
		{
			return spent.GetError();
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

	GltfRig::GltfRig(
		const AssetLoadContext& context, const cgltf_data& data, GltfBudget& budget, std::vector<SceneNode> scene)
		: m_Context(context), m_Data(data), m_Budget(budget), m_Scene(std::move(scene))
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

	// Puts the skins whose skeletons would share a node, or an entity, into one group. The joints of a group are the
	// joints of its skins and every node from them up to the anchor, the lowest node that is above all of them and may
	// be an entity. A group takes what it finds on the way: the time is proportional to the file, whatever refers to
	// what.
	void GltfRig::GroupSkins(const std::map<size_t, std::vector<uint32_t>>& skins)
	{
		const auto parentOf = [this](int32_t node) { return m_Scene[static_cast<size_t>(node)].Node.Parent; };
		// Scene indices are in pre-order: the nodes below `node` are those from it to `last`.
		std::vector<int32_t> last(m_Scene.size());
		for (size_t node = m_Scene.size(); node-- > 0;)
		{
			last[node] = std::max(last[node], static_cast<int32_t>(node));
			if (const int32_t parent = m_Scene[node].Node.Parent; parent >= 0)
			{
				last[static_cast<size_t>(parent)] = std::max(last[static_cast<size_t>(parent)], last[node]);
			}
		}
		// The lowest node, from `node` upwards, that `other` is or is below and that may be an entity. Joints are no
		// entities, and a node that a clip moves above the joints belongs to the pose too (the armature of a root
		// motion): the entity is further up.
		const auto findEntity = [&](int32_t node, int32_t other) {
			while (node >= 0
			       && (node > other || last[static_cast<size_t>(node)] < other || m_IsJoint[static_cast<size_t>(node)]
			           || m_Animated[static_cast<size_t>(node)]))
			{
				node = parentOf(node);
			}
			return node;
		};

		struct Draft
		{
			int32_t MergedInto = -1;
			int32_t Anchor = -1;
		};
		std::vector<Draft> drafts;
		std::vector<int32_t> owner(m_Scene.size(), -1); // the draft a node is a joint of
		std::map<int32_t, int32_t> draftOfAnchor;
		std::vector<std::pair<int32_t, int32_t>> pending; // drafts that touch
		const auto find = [&](int32_t draft) {
			while (drafts[static_cast<size_t>(draft)].MergedInto >= 0)
			{
				const int32_t next = drafts[static_cast<size_t>(draft)].MergedInto;
				if (const int32_t after = drafts[static_cast<size_t>(next)].MergedInto; after >= 0)
				{
					drafts[static_cast<size_t>(draft)].MergedInto = after;
				}
				draft = next;
			}
			return draft;
		};
		const auto anchorOf = [&](int32_t draft) { return drafts[static_cast<size_t>(find(draft))].Anchor; };
		// Makes `node` and the nodes above it, below the anchor of `draft`, joints of the draft.
		const auto claim = [&](int32_t node, int32_t draft) {
			const int32_t anchor = drafts[static_cast<size_t>(draft)].Anchor;
			while (node > anchor)
			{
				const int32_t found = owner[static_cast<size_t>(node)];
				if (found >= 0 && find(found) == draft)
				{
					return;
				}
				if (const auto entity = draftOfAnchor.find(node); entity != draftOfAnchor.end())
				{
					pending.emplace_back(draft, entity->second); // its entity would be a joint of this one
				}
				if (found >= 0)
				{
					pending.emplace_back(draft, found);
					node = anchorOf(found); // up to there the nodes are joints already
					continue;
				}
				owner[static_cast<size_t>(node)] = draft;
				node = parentOf(node);
			}
		};
		const auto settle = [&](int32_t draft) {
			const int32_t anchor = drafts[static_cast<size_t>(draft)].Anchor;
			const auto [entity, added] = draftOfAnchor.try_emplace(anchor, draft);
			if (!added)
			{
				pending.emplace_back(draft, entity->second);
			}
			if (anchor >= 0 && owner[static_cast<size_t>(anchor)] >= 0)
			{
				pending.emplace_back(draft, owner[static_cast<size_t>(anchor)]);
			}
		};
		for (const auto& [skin, joints] : skins)
		{
			const auto draft = static_cast<int32_t>(drafts.size());
			const auto [lowest, highest] = std::ranges::minmax(joints);
			drafts.push_back({ -1, findEntity(parentOf(static_cast<int32_t>(lowest)), static_cast<int32_t>(highest)) });
			for (const uint32_t joint : joints)
			{
				claim(static_cast<int32_t>(joint), draft);
			}
			settle(draft);
			while (!pending.empty())
			{
				const int32_t into = find(pending.back().first);
				const int32_t from = find(pending.back().second);
				pending.pop_back();
				if (into == from)
				{
					continue;
				}
				const int32_t first = drafts[static_cast<size_t>(into)].Anchor;
				const int32_t second = drafts[static_cast<size_t>(from)].Anchor;
				for (const int32_t side : { into, from })
				{
					const auto entity = draftOfAnchor.find(drafts[static_cast<size_t>(side)].Anchor);
					if (entity != draftOfAnchor.end() && find(entity->second) == side)
					{
						draftOfAnchor.erase(entity);
					}
				}
				drafts[static_cast<size_t>(from)].MergedInto = into;
				if (first != second)
				{
					drafts[static_cast<size_t>(into)].Anchor = findEntity(first, second);
					claim(first, into);
					claim(second, into);
				}
				settle(into);
			}
		}

		std::map<int32_t, size_t> groupOfDraft;
		int32_t index = 0;
		for (const auto& [skin, joints] : skins)
		{
			const int32_t draft = find(index++);
			const auto [found, added] = groupOfDraft.try_emplace(draft, m_Groups.size());
			if (added)
			{
				m_Groups.emplace_back().Anchor = drafts[static_cast<size_t>(draft)].Anchor;
			}
			m_Groups[found->second].Skins.push_back(skin);
		}
		for (uint32_t node = 0; node < owner.size(); ++node)
		{
			if (owner[node] >= 0)
			{
				m_Groups[groupOfDraft.at(find(owner[node]))].Closure.push_back(node);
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
		GroupSkins(skins);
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
		std::erase_if(m_Groups, [this](const Group& group) {
			if (group.Closure.size() <= Skeleton::MaxJoints)
			{
				return false;
			}
			Warn(std::format(
				"a skeleton of skin {} has {} joints, more than {}; its meshes are not skinned", group.Skins.front(),
				group.Closure.size(), Skeleton::MaxJoints));
			return true;
		});
		m_JointOfNode.assign(m_Scene.size(), {});
		for (size_t groupIndex = 0; groupIndex < m_Groups.size(); ++groupIndex)
		{
			Group& group = m_Groups[groupIndex];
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
				// Parents come first, and those of a joint are joints of its group or no joints at all.
				const JointOfNode parent =
					source.Parent >= 0 ? m_JointOfNode[static_cast<size_t>(source.Parent)] : JointOfNode();
				joint.Parent =
					parent.Group == static_cast<int32_t>(groupIndex) ? static_cast<int32_t>(parent.Joint) : -1;
				joint.Rest = { source.Translation, source.Rotation, source.Scale };
				m_JointOfNode[node] = { static_cast<int32_t>(groupIndex), static_cast<uint16_t>(joints.size()) };
				joints.push_back(std::move(joint));
			}

			std::vector<bool> bound(joints.size(), false);
			for (const size_t skin : group.Skins)
			{
				const cgltf_skin& gltfSkin = m_Data.skins[skin];
				std::vector<glm::mat4> matrices(gltfSkin.joints_count, glm::mat4(1.0f));
				if (gltfSkin.inverse_bind_matrices != nullptr)
				{
					const Result<std::vector<float>> values =
						ReadAccessor(gltfSkin.inverse_bind_matrices, 16, m_Budget);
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
				if (Result<void> spent = m_Budget.Spend(joints.size(), sizeof(glm::mat4)); !spent)
				{
					return spent;
				}
				SkinBinding binding;
				binding.InverseBind.assign(joints.size(), glm::mat4(1.0f));
				std::vector<bool> used(joints.size(), false);
				for (size_t index = 0; index < gltfSkin.joints_count; ++index)
				{
					const uint16_t joint = m_JointOfNode[m_SceneOfNode.at(gltfSkin.joints[index])].Joint;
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
			group.RestModel.resize(group.Closure.size());
			ComputeModelMatrices(*group.Asset, group.Asset->GetRestPose(), group.RestModel);
			for (const size_t skin : group.Skins)
			{
				m_Bindings.at(skin).Skeleton = group.Handle;
				m_Bindings.at(skin).Group = static_cast<int32_t>(groupIndex);
			}
		}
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
		const auto [found, added] =
			m_AnimatorOfOutput.try_emplace(outputNode, static_cast<int32_t>(m_Animators.size()));
		if (added)
		{
			m_Animators.push_back({ outputNode, skeleton, {} });
		}
		else if (skeleton.IsValid())
		{
			m_Animators[static_cast<size_t>(found->second)].Skeleton = skeleton;
		}
		return found->second;
	}

	uint32_t GltfRig::GetHolder(const JointOfNode& joint)
	{
		const auto [found, added] = m_Holders.try_emplace({ joint.Group, joint.Joint }, 0);
		if (!added)
		{
			return found->second;
		}
		const Group& group = m_Groups[static_cast<size_t>(joint.Group)];
		const JointPose rest = PoseOfMatrix(group.RestModel[joint.Joint]);
		ModelNode holder;
		holder.Name = group.Asset->GetJoints()[joint.Joint].Name;
		holder.Translation = rest.Translation;
		holder.Rotation = rest.Rotation;
		holder.Scale = rest.Scale;
		const int32_t anchor = group.Anchor >= 0 ? m_OutputOfScene[static_cast<size_t>(group.Anchor)] : -1;
		holder.AttachJoint = holder.Name;
		holder.AttachAnimator = GetAnimator(anchor, group.Handle);
		found->second = AddOutput(std::move(holder), anchor);
		return found->second;
	}

	// Makes the entity of a scene node whose parents have been through here.
	void GltfRig::EmitNode(uint32_t scene, AssetHandle mesh)
	{
		const SceneNode& source = m_Scene[scene];
		ModelNode node = source.Node;
		node.Mesh = mesh;
		const bool hasContent = node.Mesh.IsValid() || node.Camera.has_value() || node.DirectionalLight.has_value()
			|| node.PointLight.has_value() || node.SpotLight.has_value();
		if (const SkinBinding* skin = node.Mesh.IsValid() ? FindSkin(source.Gltf->skin) : nullptr)
		{
			// The anchor is above every joint, and the skinned mesh need not be below it: the animator is made when the
			// layout is complete (Node holds the index of the group until then).
			node.Skin = skin->Group;
		}
		const int32_t parent = source.Node.Parent;
		const JointOfNode parentJoint = parent >= 0 ? m_JointOfNode[static_cast<size_t>(parent)] : JointOfNode();
		const JointOfNode& joint = m_JointOfNode[scene];
		if (joint.Group < 0)
		{
			// What hangs at a joint hangs at the entity that follows it.
			const int32_t to = parentJoint.Group >= 0 ? static_cast<int32_t>(GetHolder(parentJoint))
				: parent >= 0                         ? m_OutputOfScene[static_cast<size_t>(parent)]
													  : -1;
			m_OutputOfScene[scene] = static_cast<int32_t>(AddOutput(std::move(node), to));
		}
		else if (hasContent)
		{
			// Joints are no entities, but a joint may also be a camera or a mesh.
			node.Translation = glm::vec3(0.0f);
			node.Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			node.Scale = glm::vec3(1.0f);
			const uint32_t holder = GetHolder(joint);
			m_OutputOfScene[scene] = static_cast<int32_t>(AddOutput(std::move(node), static_cast<int32_t>(holder)));
		}
	}

	Result<RigLayout> GltfRig::BuildLayout(const std::vector<AssetHandle>& meshOfNode)
	{
		GB_CORE_ASSERT(meshOfNode.size() == m_Scene.size(), "one mesh handle per scene node");
		m_OutputOfScene.assign(m_Scene.size(), -1);
		for (uint32_t index = 0; index < m_Scene.size(); ++index)
		{
			EmitNode(index, meshOfNode[index]);
		}
		std::set<std::pair<int32_t, std::string_view>> names;
		for (const Output& output : m_Outputs)
		{
			m_IsFirstOfName.push_back(names.emplace(output.Node.Parent, output.Node.Name).second);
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
