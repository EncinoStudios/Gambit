#include "gbpch.h"

#include "Gambit/Renderer/Model.h"

#include "Gambit/Reflection/TypeRegistry.h"
#include "Gambit/Serialization/FieldSerializer.h"

namespace Gambit
{
	Result<ModelImportSettings>
	ParseModelImportSettings(const TypeRegistry& types, const Json& settings, LoadReport& report)
	{
		const Ref<const StructInfo> info = types.FindStruct<ModelImportSettings>();
		GB_CORE_VERIFY(info != nullptr, "the TypeRegistry lacks the renderer types (RegisterEngineTypes)");
		ModelImportSettings parsed;
		if (Result<void> read = StructFromJson(*info, settings, &parsed, "/ImportSettings", report); !read)
		{
			return read.GetError();
		}
		return parsed;
	}

	void RegisterModelTypes(TypeRegistry& registry)
	{
		registry.RegisterStruct<ModelImportSettings>("ModelImportSettings")
			.Field(
				"ImportColliders", &ModelImportSettings::ImportColliders,
				Attr::Tooltip{ "Nodes named ..._COL, _CONVEXCOL, _BOXCOL, _SPHERECOL or _CAPSULECOL become colliders" })
			.Field(
				"ImportLights", &ModelImportSettings::ImportLights,
				Attr::Tooltip{ "The lights of the file become light components" })
			.Field(
				"ImportCameras", &ModelImportSettings::ImportCameras,
				Attr::Tooltip{ "The cameras of the file become camera components, never the primary one" });
	}

	Model::Model(std::vector<ModelNode> nodes, std::vector<SubAssetRef> subAssets, std::vector<ModelAnimator> animators)
		: m_Nodes(std::move(nodes)), m_SubAssets(std::move(subAssets)), m_Animators(std::move(animators))
	{
		const auto isAnimator = [this](int32_t animator) {
			return animator >= 0 && static_cast<size_t>(animator) < m_Animators.size();
		};
		for (const ModelAnimator& animator : m_Animators)
		{
			GB_CORE_VERIFY(
				animator.Node >= -1 && animator.Node < static_cast<int32_t>(m_Nodes.size()),
				"a model's animator is at a node that does not exist");
		}
		for (const ModelNode& node : m_Nodes)
		{
			GB_CORE_VERIFY(node.Skin == -1 || isAnimator(node.Skin), "a model node names no animator");
			GB_CORE_VERIFY(node.AttachJoint.empty() || isAnimator(node.AttachAnimator), "a holder names no animator");
		}
		for (size_t index = 0; index < m_Nodes.size(); ++index)
		{
			const ModelNode& node = m_Nodes[index];
			GB_CORE_VERIFY(
				node.Parent < static_cast<int32_t>(index), "model node {} comes before its parent {}", index,
				node.Parent);
			if (node.Parent < 0)
			{
				m_Roots.push_back(static_cast<uint32_t>(index));
			}
			else
			{
				const std::vector<uint32_t>& siblings = m_Nodes[static_cast<size_t>(node.Parent)].Children;
				GB_CORE_VERIFY(
					std::ranges::find(siblings, static_cast<uint32_t>(index)) != siblings.end(),
					"model node {} is missing from its parent's children", index);
			}
		}
		for (const SubAssetRef& subAsset : m_SubAssets)
		{
			GB_CORE_VERIFY(
				subAsset.Handle.IsValid() && subAsset.Object != nullptr,
				"a model's sub-asset needs a handle and an asset");
		}
	}

	std::vector<AssetHandle> Model::GetSubAssetHandles(AssetType type) const
	{
		std::vector<AssetHandle> handles;
		for (const SubAssetRef& subAsset : m_SubAssets)
		{
			if (subAsset.Object->GetType() == type)
			{
				handles.push_back(subAsset.Handle);
			}
		}
		return handles;
	}
}
