#include "gbpch.h"

#include "Gambit/Renderer/Passes/DebugViewPass.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"
#include "Gambit/Renderer/Passes/TonemapPass.h"

namespace Gambit
{
	namespace
	{
		struct DebugViewConstants
		{
			uint32_t Mode = 0;
			uint32_t EncodeSrgb = 0;
		};
	}

	DebugViewPass::DebugViewPass(GraphicsDevice& device)
		: m_Device(device)
	{
		Result<nvrhi::BindingLayoutHandle> layout = CreateBindingLayout(
			device,
			MakeBindingLayoutDesc(
				nvrhi::ShaderType::Pixel, 0,
				{ nvrhi::BindingLayoutItem::Texture_SRV(0), nvrhi::BindingLayoutItem::Texture_SRV(1),
		          nvrhi::BindingLayoutItem::PushConstants(2, sizeof(DebugViewConstants)) }));
		GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
		m_Layout = *layout;
	}

	Result<nvrhi::BindingSetHandle> DebugViewPass::CreateBindings(nvrhi::ITexture* depth, nvrhi::ITexture* normals)
	{
		return CreateBindingSet(
			m_Device, m_Layout,
			{ nvrhi::BindingSetItem::Texture_SRV(0, depth), nvrhi::BindingSetItem::Texture_SRV(1, normals),
		      nvrhi::BindingSetItem::PushConstants(2, sizeof(DebugViewConstants)) });
	}

	Result<void> DebugViewPass::Execute(
		nvrhi::ICommandList& commandList, nvrhi::IBindingSet* bindings, RenderDebugView mode,
		nvrhi::IFramebuffer* output)
	{
		const nvrhi::FramebufferInfoEx& info = output->getFramebufferInfo();
		auto found = std::ranges::find(
			m_Pipelines, static_cast<const nvrhi::FramebufferInfo&>(info),
			&std::pair<nvrhi::FramebufferInfo, nvrhi::GraphicsPipelineHandle>::first);
		if (found == m_Pipelines.end())
		{
			const std::array layouts = { m_Layout };
			Result<nvrhi::GraphicsPipelineHandle> created =
				CreateFullscreenPipeline(m_Device, "DebugView.frag", info, layouts);
			if (!created)
			{
				return created.GetError();
			}
			m_Pipelines.emplace_back(info, *created);
			found = std::prev(m_Pipelines.end());
		}
		DebugViewConstants constants;
		constants.Mode = static_cast<uint32_t>(mode);
		constants.EncodeSrgb = TonemapPass::NeedsSrgbEncoding(info.colorFormats[0]) ? 1u : 0u;
		DrawFullscreenTriangle(
			commandList, MakeGraphicsState(found->second, output).addBindingSet(bindings),
			std::as_bytes(std::span(&constants, 1)));
		return {};
	}
}
