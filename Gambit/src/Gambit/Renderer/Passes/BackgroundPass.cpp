#include "gbpch.h"

#include "Gambit/Renderer/Passes/BackgroundPass.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"

namespace Gambit
{
	namespace
	{
		struct BackgroundConstants
		{
			glm::vec4 Color{ 0.0f };
			float PreExposureEV100 = 0.0f;
			float ExposureCompensation = 0.0f;
		};
	}

	BackgroundPass::BackgroundPass(GraphicsDevice& device)
		: m_Device(device)
	{
		Result<nvrhi::BindingLayoutHandle> layout = CreateBindingLayout(
			device,
			MakeBindingLayoutDesc(
				nvrhi::ShaderType::Pixel, 0,
				{ nvrhi::BindingLayoutItem::StructuredBuffer_SRV(0),
		          nvrhi::BindingLayoutItem::PushConstants(1, sizeof(BackgroundConstants)) }));
		GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
		m_Layout = *layout;
	}

	Result<nvrhi::BindingSetHandle> BackgroundPass::CreateBindings(nvrhi::IBuffer* exposure)
	{
		return CreateBindingSet(
			m_Device, m_Layout,
			{ nvrhi::BindingSetItem::StructuredBuffer_SRV(0, exposure),
		      nvrhi::BindingSetItem::PushConstants(1, sizeof(BackgroundConstants)) });
	}

	Result<void> BackgroundPass::Execute(
		nvrhi::ICommandList& commandList, nvrhi::IBindingSet* bindings, const glm::vec3& color, float preExposureEV100,
		float exposureCompensation, nvrhi::IFramebuffer* sceneColor)
	{
		if (!m_Pipeline)
		{
			// Behind the surfaces: what they leave of a pixel (1 - alpha) takes this color.
			nvrhi::BlendState::RenderTarget behind;
			behind.enableBlend()
				.setSrcBlend(nvrhi::BlendFactor::InvDstAlpha)
				.setDestBlend(nvrhi::BlendFactor::One)
				.setSrcBlendAlpha(nvrhi::BlendFactor::InvDstAlpha)
				.setDestBlendAlpha(nvrhi::BlendFactor::One);
			const std::array layouts = { m_Layout };
			Result<nvrhi::GraphicsPipelineHandle> created = CreateFullscreenPipeline(
				m_Device, "Background.frag", sceneColor->getFramebufferInfo(), layouts, behind);
			if (!created)
			{
				return created.GetError();
			}
			m_Pipeline = *created;
		}
		BackgroundConstants constants;
		constants.Color = glm::vec4(color, 1.0f);
		constants.PreExposureEV100 = preExposureEV100;
		constants.ExposureCompensation = exposureCompensation;
		DrawFullscreenTriangle(
			commandList, MakeGraphicsState(m_Pipeline, sceneColor).addBindingSet(bindings),
			std::as_bytes(std::span(&constants, 1)));
		return {};
	}
}
