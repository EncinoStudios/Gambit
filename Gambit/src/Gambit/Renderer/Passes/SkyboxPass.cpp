#include "gbpch.h"

#include "Gambit/Renderer/Passes/SkyboxPass.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"
#include "Gambit/RHI/ShaderCache.h"
#include "Gambit/Renderer/GpuTypes.h"

namespace Gambit
{
	SkyboxPass::SkyboxPass(GraphicsDevice& device, nvrhi::IBindingLayout* frameLayout)
		: m_Device(device), m_FrameLayout(frameLayout)
	{}

	Result<void> SkyboxPass::Execute(const SceneFrame& frame)
	{
		nvrhi::IFramebuffer* framebuffer = frame.Targets.SceneFramebuffer;
		if (!m_Pipeline)
		{
			ShaderCache& shaders = m_Device.GetShaderCache();
			const Result<nvrhi::ShaderHandle> vertex =
				shaders.Get("FullscreenTriangle.vert", nvrhi::ShaderType::Vertex);
			if (!vertex)
			{
				return vertex.GetError();
			}
			const Result<nvrhi::ShaderHandle> pixel = shaders.Get("Skybox.frag", nvrhi::ShaderType::Pixel);
			if (!pixel)
			{
				return pixel.GetError();
			}
			nvrhi::RenderState state;
			// The triangle lies on the far plane (z = 0, reversed depth), where nothing was drawn.
			state.depthStencilState.setDepthTestEnable(true).setDepthWriteEnable(false).setDepthFunc(
				nvrhi::ComparisonFunc::GreaterOrEqual);
			state.rasterState.setCullNone();
			m_Pipeline = m_Device.GetNvrhiDevice()->createGraphicsPipeline(
				nvrhi::GraphicsPipelineDesc()
					.setVertexShader(*vertex)
					.setPixelShader(*pixel)
					.setRenderState(state)
					.addBindingLayout(m_FrameLayout),
				framebuffer->getFramebufferInfo());
			if (!m_Pipeline)
			{
				return Error("NVRHI could not create the skybox pipeline (see the log)");
			}
		}
		nvrhi::GraphicsState state = MakeGraphicsState(m_Pipeline, framebuffer);
		state.addBindingSet(frame.FrameBindingSet);
		// The frame layout declares the draws' push constants, which NVRHI wants set although the skybox reads none.
		const Gpu::DrawConstants unused;
		DrawFullscreenTriangle(frame.CommandList, state, std::as_bytes(std::span(&unused, 1)));
		return {};
	}
}
