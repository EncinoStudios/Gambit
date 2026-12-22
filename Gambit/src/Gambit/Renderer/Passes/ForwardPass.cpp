#include "gbpch.h"

#include "Gambit/Renderer/Passes/ForwardPass.h"

namespace Gambit
{
	Result<uint64_t> ForwardPass::ExecuteOpaque(const SceneFrame& frame)
	{
		// Alpha is the coverage of the surfaces drawn: the background (D-068) and the metering read it.
		frame.CommandList.clearTextureFloat(frame.Targets.SceneColor, nvrhi::AllSubresources, nvrhi::Color(0.0f));
		return DrawCommands(
			frame.CommandList, m_Pipelines, frame.Draws.Opaque, false, frame.Targets.SceneFramebuffer,
			frame.FrameBindingSet, frame.LightingBindingSet);
	}

	Result<uint64_t> ForwardPass::ExecuteTransparent(const SceneFrame& frame)
	{
		return DrawCommands(
			frame.CommandList, m_Pipelines, frame.Draws.Transparent, false, frame.Targets.SceneFramebuffer,
			frame.FrameBindingSet, frame.LightingBindingSet);
	}
}
