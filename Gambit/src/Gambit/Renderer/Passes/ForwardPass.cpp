#include "gbpch.h"

#include "Gambit/Renderer/Passes/ForwardPass.h"

namespace Gambit
{
	Result<uint64_t> ForwardPass::ExecuteOpaque(const SceneFrame& frame)
	{
		const glm::vec4& clear = frame.ClearColor;
		frame.CommandList.clearTextureFloat(
			frame.Targets.SceneColor, nvrhi::AllSubresources, nvrhi::Color(clear.r, clear.g, clear.b, clear.a));
		return DrawCommands(
			frame.CommandList, m_Pipelines, frame.Draws.Opaque, false, frame.Targets.SceneFramebuffer,
			frame.FrameBindingSet);
	}

	Result<uint64_t> ForwardPass::ExecuteTransparent(const SceneFrame& frame)
	{
		return DrawCommands(
			frame.CommandList, m_Pipelines, frame.Draws.Transparent, false, frame.Targets.SceneFramebuffer,
			frame.FrameBindingSet);
	}
}
