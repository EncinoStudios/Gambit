#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Math/Math.h"

#include <nvrhi/nvrhi.h>

#include <cstdint>

namespace Gambit
{
	class GraphicsDevice;

	struct AutoExposureSettings
	{
		float PreExposureEV100 = 10.0f; // what the scene color was pre-exposed with
		float MinEV100 = -4.0f;
		float MaxEV100 = 20.0f;
		float Blend = 1.0f; // how much of the way to the measured exposure this frame goes (1: all of it)
	};

	// Auto exposure (D-049): a histogram of the scene's log luminance, the mean of its middle (10th to 90th
	// percentile, black left out), and the exposure buffer moved towards the EV100 that shows that mean as middle grey.
	// Runs on the GPU; nothing is read back. Inputs: the HDR scene color. In and out: the view's exposure buffer.
	class AutoExposurePass
	{
	public:
		static constexpr uint32_t Bins = 256;

		explicit AutoExposurePass(GraphicsDevice& device);

		[[nodiscard]] Result<nvrhi::BindingSetHandle>
		CreateBindings(nvrhi::ITexture* sceneColor, nvrhi::IBuffer* exposure);
		[[nodiscard]] Result<void> Execute(
			nvrhi::ICommandList& commandList, nvrhi::IBindingSet* bindings, glm::uvec2 size,
			const AutoExposureSettings& settings);

	private:
		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_Layout;
		nvrhi::BufferHandle m_Histogram; // scratch, cleared every time
		nvrhi::ComputePipelineHandle m_HistogramPipeline;
		nvrhi::ComputePipelineHandle m_AdaptPipeline;
	};
}
