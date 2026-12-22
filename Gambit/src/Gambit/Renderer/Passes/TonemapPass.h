#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Project/ProjectSettings.h"

#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <utility>
#include <vector>

namespace Gambit
{
	class GraphicsDevice;

	// What the output pass does to the HDR picture, in this order: exposure, bloom, white balance, saturation,
	// contrast, tonemapping.
	struct TonemapSettings
	{
		Tonemapper Operator = Tonemapper::ACES;
		float PreExposureEV100 = 15.0f; // what the scene color was pre-exposed with
		float ExposureCompensation = 0.0f;
		float BloomIntensity = 0.0f;
		float Contrast = 1.0f;
		float Saturation = 1.0f;
		float Temperature = 0.0f;
		float Tint = 0.0f;
	};

	// The output pass (D-049): maps the pre-exposed HDR scene color into the output framebuffer, sRGB-encoding the
	// values for UNORM outputs (sRGB formats encode in hardware, float formats take linear values). Inputs: the scene
	// color, the bloom (read when BloomIntensity > 0) and the exposure buffer, whose one float is the EV100 the view
	// is exposed with. Output: the framebuffer's only color attachment, of the scene color's size.
	class TonemapPass
	{
	public:
		explicit TonemapPass(GraphicsDevice& device);

		[[nodiscard]] Result<nvrhi::BindingSetHandle>
		CreateBindings(nvrhi::ITexture* sceneColor, nvrhi::ITexture* bloom, nvrhi::IBuffer* exposure);
		[[nodiscard]] Result<void> Execute(
			nvrhi::ICommandList& commandList, nvrhi::IBindingSet* bindings, const TonemapSettings& settings,
			nvrhi::IFramebuffer* output);

		// Whether the shaders must sRGB-encode linear colors themselves for a target of this format.
		[[nodiscard]] static bool NeedsSrgbEncoding(nvrhi::Format format) noexcept;

	private:
		[[nodiscard]] Result<nvrhi::IGraphicsPipeline*> GetPipeline(const nvrhi::FramebufferInfo& info);

		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_Layout;
		nvrhi::SamplerHandle m_Sampler;
		// One pipeline per kind of framebuffer (formats of the color and depth attachments).
		std::vector<std::pair<nvrhi::FramebufferInfo, nvrhi::GraphicsPipelineHandle>> m_Pipelines;
	};
}
