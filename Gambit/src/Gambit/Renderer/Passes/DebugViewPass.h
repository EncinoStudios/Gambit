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
	// normals. Output: the framebuffer's only color attachment, of the view's size.
	class DebugViewPass
	{
	public:
		explicit DebugViewPass(GraphicsDevice& device);

		[[nodiscard]] Result<nvrhi::BindingSetHandle> CreateBindings(nvrhi::ITexture* depth, nvrhi::ITexture* normals);
		[[nodiscard]] Result<void> Execute(
			nvrhi::ICommandList& commandList, nvrhi::IBindingSet* bindings, RenderDebugView mode,
			nvrhi::IFramebuffer* output);

	private:
		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_Layout;
		// One pipeline per kind of framebuffer.
		std::vector<std::pair<nvrhi::FramebufferInfo, nvrhi::GraphicsPipelineHandle>> m_Pipelines;
	};
}
