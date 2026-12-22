#include "gbpch.h"

#include "Gambit/Renderer/Passes/DebugViewPass.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"
#include "Gambit/Renderer/GpuTypes.h"

namespace Gambit
{
	DebugViewPass::DebugViewPass(
		GraphicsDevice& device, nvrhi::IBindingLayout* frameLayout, nvrhi::IBindingLayout* lightingLayout)
		: m_Device(device), m_FrameLayout(frameLayout), m_LightingLayout(lightingLayout)
	{
		Result<nvrhi::BindingLayoutHandle> layout = CreateBindingLayout(
			device,
			MakeBindingLayoutDesc(
				nvrhi::ShaderType::Pixel, Gpu::MaterialSet,
				{ nvrhi::BindingLayoutItem::Texture_SRV(0), nvrhi::BindingLayoutItem::Texture_SRV(1) }));
		GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
		m_Layout = *layout;
	}

	Result<nvrhi::BindingSetHandle> DebugViewPass::CreateBindings(nvrhi::ITexture* depth, nvrhi::ITexture* normals)
	{
		return CreateBindingSet(
			m_Device, m_Layout,
			{ nvrhi::BindingSetItem::Texture_SRV(0, depth), nvrhi::BindingSetItem::Texture_SRV(1, normals) });
	}

	Result<void> DebugViewPass::Execute(
		nvrhi::ICommandList& commandList, nvrhi::IBindingSet* frameBindings, nvrhi::IBindingSet* bindings,
		nvrhi::IBindingSet* lightingBindings, nvrhi::IFramebuffer* output)
	{
		const nvrhi::FramebufferInfoEx& info = output->getFramebufferInfo();
		auto found = std::ranges::find(
			m_Pipelines, static_cast<const nvrhi::FramebufferInfo&>(info),
			&std::pair<nvrhi::FramebufferInfo, nvrhi::GraphicsPipelineHandle>::first);
		if (found == m_Pipelines.end())
		{
			const std::array layouts = { m_FrameLayout, m_Layout, m_LightingLayout };
			Result<nvrhi::GraphicsPipelineHandle> created =
				CreateFullscreenPipeline(m_Device, "DebugView.frag", info, layouts);
			if (!created)
			{
				return created.GetError();
			}
			m_Pipelines.emplace_back(info, *created);
			found = std::prev(m_Pipelines.end());
		}
		nvrhi::GraphicsState state = MakeGraphicsState(found->second, output);
		state.addBindingSet(frameBindings).addBindingSet(bindings).addBindingSet(lightingBindings);
		// The frame layout declares the draws' push constants, which NVRHI wants set although nothing reads them.
		const Gpu::DrawConstants unused;
		DrawFullscreenTriangle(commandList, state, std::as_bytes(std::span(&unused, 1)));
		return {};
	}
}
