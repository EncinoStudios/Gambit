#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Math/Math.h"

#include <nvrhi/nvrhi.h>

namespace Gambit
{
	class GraphicsDevice;

	// Fills what no surface covers of the scene color with a view's ClearColor, a display color (D-068): it is divided
	// by the exposure the view is shown with, which auto exposure only knows on the GPU, so this runs after it. Inputs:
	// the scene color, whose alpha says how much of a pixel surfaces cover, and the exposure buffer. Output: the scene
	// color, with the color behind what it holds.
	class BackgroundPass
	{
	public:
		explicit BackgroundPass(GraphicsDevice& device);

		[[nodiscard]] Result<nvrhi::BindingSetHandle> CreateBindings(nvrhi::IBuffer* exposure);
		[[nodiscard]] Result<void> Execute(
			nvrhi::ICommandList& commandList, nvrhi::IBindingSet* bindings, const glm::vec3& color,
			float preExposureEV100, float exposureCompensation, nvrhi::IFramebuffer* sceneColor);

	private:
		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_Layout;
		nvrhi::GraphicsPipelineHandle m_Pipeline; // made on first use, for the scene color's format
	};
}
