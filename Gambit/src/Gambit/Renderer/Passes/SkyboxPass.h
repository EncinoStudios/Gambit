#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Renderer/Passes/SceneDrawList.h"

#include <nvrhi/nvrhi.h>

namespace Gambit
{
	class GraphicsDevice;

	// Draws the environment behind everything: a fullscreen triangle on the far plane, kept where the depth buffer
	// still holds it. Reads the frame binding set (set 0).
	class SkyboxPass
	{
	public:
		SkyboxPass(GraphicsDevice& device, nvrhi::IBindingLayout* frameLayout);

		[[nodiscard]] Result<void> Execute(const SceneFrame& frame);

	private:
		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_FrameLayout;
		nvrhi::GraphicsPipelineHandle m_Pipeline; // made on first use, for the view targets' formats
	};
}
