#include "gbpch.h"

#include "Gambit/Renderer/Passes/TonemapPass.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"

namespace Gambit
{
	namespace
	{
		struct TonemapConstants
		{
			uint32_t EncodeSrgb = 0;
			uint32_t Operator = 0;
			float PreExposureEV100 = 0.0f;
			float ExposureCompensation = 0.0f;
			float BloomIntensity = 0.0f;
			float Contrast = 1.0f;
			float Saturation = 1.0f;
			float Temperature = 0.0f;
			float Tint = 0.0f;
		};
	}

	TonemapPass::TonemapPass(GraphicsDevice& device)
		: m_Device(device)
	{
		Result<nvrhi::BindingLayoutHandle> layout = CreateBindingLayout(
			device,
			MakeBindingLayoutDesc(
				nvrhi::ShaderType::Pixel, 0,
				{ nvrhi::BindingLayoutItem::Texture_SRV(0), nvrhi::BindingLayoutItem::Texture_SRV(1),
		          nvrhi::BindingLayoutItem::Sampler(2), nvrhi::BindingLayoutItem::StructuredBuffer_SRV(3),
		          nvrhi::BindingLayoutItem::PushConstants(4, sizeof(TonemapConstants)) }));
		GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
		m_Layout = *layout;
		m_Sampler = device.GetNvrhiDevice()->createSampler(
			nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::ClampToEdge));
		GB_CORE_VERIFY(m_Sampler != nullptr, "NVRHI could not create a sampler");
	}

	bool TonemapPass::NeedsSrgbEncoding(nvrhi::Format format) noexcept
	{
		const nvrhi::FormatInfo& info = nvrhi::getFormatInfo(format);
		return info.kind == nvrhi::FormatKind::Normalized && !info.isSRGB;
	}

	Result<nvrhi::IGraphicsPipeline*> TonemapPass::GetPipeline(const nvrhi::FramebufferInfo& info)
	{
		const auto found = std::ranges::find(
			m_Pipelines, info, &std::pair<nvrhi::FramebufferInfo, nvrhi::GraphicsPipelineHandle>::first);
		if (found != m_Pipelines.end())
		{
			return found->second.Get();
		}
		const std::array layouts = { m_Layout };
		Result<nvrhi::GraphicsPipelineHandle> created =
			CreateFullscreenPipeline(m_Device, "Tonemap.frag", info, layouts);
		if (!created)
		{
			return created.GetError();
		}
		m_Pipelines.emplace_back(info, *created);
		return m_Pipelines.back().second.Get();
	}

	Result<nvrhi::BindingSetHandle>
	TonemapPass::CreateBindings(nvrhi::ITexture* sceneColor, nvrhi::ITexture* bloom, nvrhi::IBuffer* exposure)
	{
		return CreateBindingSet(
			m_Device, m_Layout,
			{ nvrhi::BindingSetItem::Texture_SRV(0, sceneColor), nvrhi::BindingSetItem::Texture_SRV(1, bloom),
		      nvrhi::BindingSetItem::Sampler(2, m_Sampler), nvrhi::BindingSetItem::StructuredBuffer_SRV(3, exposure),
		      nvrhi::BindingSetItem::PushConstants(4, sizeof(TonemapConstants)) });
	}

	Result<void> TonemapPass::Execute(
		nvrhi::ICommandList& commandList, nvrhi::IBindingSet* bindings, const TonemapSettings& settings,
		nvrhi::IFramebuffer* output)
	{
		const nvrhi::FramebufferInfoEx& info = output->getFramebufferInfo();
		if (info.colorFormats.size() != 1)
		{
			return Error("the tonemap pass writes to a framebuffer with one color attachment");
		}
		Result<nvrhi::IGraphicsPipeline*> pipeline = GetPipeline(info);
		if (!pipeline)
		{
			return pipeline.GetError();
		}
		TonemapConstants constants;
		constants.EncodeSrgb = NeedsSrgbEncoding(info.colorFormats[0]) ? 1u : 0u;
		constants.Operator = static_cast<uint32_t>(settings.Operator);
		constants.PreExposureEV100 = settings.PreExposureEV100;
		constants.ExposureCompensation = settings.ExposureCompensation;
		constants.BloomIntensity = std::clamp(settings.BloomIntensity, 0.0f, 1.0f);
		constants.Contrast = std::max(settings.Contrast, 0.0f);
		constants.Saturation = std::max(settings.Saturation, 0.0f);
		constants.Temperature = std::clamp(settings.Temperature, -1.0f, 1.0f);
		constants.Tint = std::clamp(settings.Tint, -1.0f, 1.0f);
		DrawFullscreenTriangle(
			commandList, MakeGraphicsState(*pipeline, output).addBindingSet(bindings),
			std::as_bytes(std::span(&constants, 1)));
		return {};
	}
}
