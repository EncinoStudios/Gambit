#include "gbpch.h"

#include "Gambit/Renderer/Passes/AutoExposurePass.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"

namespace Gambit
{
	namespace
	{
		constexpr uint32_t GroupSize = 16;
	}

	AutoExposurePass::AutoExposurePass(GraphicsDevice& device)
		: m_Device(device)
	{
		Result<nvrhi::BindingLayoutHandle> layout = CreateBindingLayout(
			device,
			MakeBindingLayoutDesc(
				nvrhi::ShaderType::Compute, 0,
				{ nvrhi::BindingLayoutItem::Texture_SRV(0), nvrhi::BindingLayoutItem::StructuredBuffer_UAV(1),
		          nvrhi::BindingLayoutItem::StructuredBuffer_UAV(2),
		          nvrhi::BindingLayoutItem::PushConstants(3, sizeof(AutoExposureSettings)) }));
		GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
		m_Layout = *layout;
		m_Histogram = device.GetNvrhiDevice()->createBuffer(nvrhi::BufferDesc()
		                                                        .setByteSize(Bins * sizeof(uint32_t))
		                                                        .setStructStride(sizeof(uint32_t))
		                                                        .setCanHaveUAVs(true)
		                                                        .setInitialState(nvrhi::ResourceStates::UnorderedAccess)
		                                                        .setKeepInitialState(true)
		                                                        .setDebugName("Luminance histogram"));
		GB_CORE_VERIFY(m_Histogram != nullptr, "NVRHI could not create the histogram buffer");
	}

	Result<nvrhi::BindingSetHandle>
	AutoExposurePass::CreateBindings(nvrhi::ITexture* sceneColor, nvrhi::IBuffer* exposure)
	{
		return CreateBindingSet(
			m_Device, m_Layout,
			{ nvrhi::BindingSetItem::Texture_SRV(0, sceneColor),
		      nvrhi::BindingSetItem::StructuredBuffer_UAV(1, m_Histogram),
		      nvrhi::BindingSetItem::StructuredBuffer_UAV(2, exposure),
		      nvrhi::BindingSetItem::PushConstants(3, sizeof(AutoExposureSettings)) });
	}

	Result<void> AutoExposurePass::Execute(
		nvrhi::ICommandList& commandList, nvrhi::IBindingSet* bindings, glm::uvec2 size,
		const AutoExposureSettings& settings)
	{
		const std::array layouts = { m_Layout };
		if (!m_HistogramPipeline)
		{
			Result<nvrhi::ComputePipelineHandle> created =
				CreateComputePipeline(m_Device, "LuminanceHistogram.comp", layouts);
			if (!created)
			{
				return created.GetError();
			}
			m_HistogramPipeline = *created;
		}
		if (!m_AdaptPipeline)
		{
			Result<nvrhi::ComputePipelineHandle> created =
				CreateComputePipeline(m_Device, "AdaptExposure.comp", layouts);
			if (!created)
			{
				return created.GetError();
			}
			m_AdaptPipeline = *created;
		}
		commandList.clearBufferUInt(m_Histogram, 0);
		commandList.setComputeState(nvrhi::ComputeState().setPipeline(m_HistogramPipeline).addBindingSet(bindings));
		commandList.setPushConstants(&settings, sizeof(settings));
		commandList.dispatch((size.x + GroupSize - 1) / GroupSize, (size.y + GroupSize - 1) / GroupSize);
		commandList.setComputeState(nvrhi::ComputeState().setPipeline(m_AdaptPipeline).addBindingSet(bindings));
		commandList.setPushConstants(&settings, sizeof(settings));
		commandList.dispatch(1);
		return {};
	}
}
