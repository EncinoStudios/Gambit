#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Renderer/Components/RenderComponents.h"

#include <nvrhi/nvrhi.h>

#include <utility>
#include <vector>

namespace Gambit
{
	class GraphicsDevice;

	// Writes what a RenderDebugView asks for into the target, instead of the picture. Inputs: the view's depth and
	// normals, set 0 (frame constants, which say what to show) and set 2 (the shadows). Output: the framebuffer's only
	// color attachment, of the view's size.
	class DebugViewPass
	{
	public:
		DebugViewPass(
			GraphicsDevice& device, nvrhi::IBindingLayout* frameLayout, nvrhi::IBindingLayout* lightingLayout);

		[[nodiscard]] Result<nvrhi::BindingSetHandle> CreateBindings(nvrhi::ITexture* depth, nvrhi::ITexture* normals);
		[[nodiscard]] Result<void> Execute(
			nvrhi::ICommandList& commandList, nvrhi::IBindingSet* frameBindings, nvrhi::IBindingSet* bindings,
			nvrhi::IBindingSet* lightingBindings, nvrhi::IFramebuffer* output);

	private:
		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_FrameLayout;
		nvrhi::BindingLayoutHandle m_Layout;
		nvrhi::BindingLayoutHandle m_LightingLayout;
		// One pipeline per kind of framebuffer.
		std::vector<std::pair<nvrhi::FramebufferInfo, nvrhi::GraphicsPipelineHandle>> m_Pipelines;
	};
}
