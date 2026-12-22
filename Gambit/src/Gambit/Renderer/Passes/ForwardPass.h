#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Renderer/Passes/MeshPipelines.h"
#include "Gambit/Renderer/Passes/SceneDrawList.h"

namespace Gambit
{
	// Shades the scene into the HDR scene color (D-032): clears it to the view's clear color and draws the opaque
	// and alpha-masked draws against the prepass's depth; after the background, the blended ones back to front. Inputs:
	// the draw lists, ViewTargets::Depth from the DepthPrepass, set 0 (frame constants and lights). Output:
	// ViewTargets::SceneColor, pre-exposed linear luminance.
	class ForwardPass
	{
	public:
		explicit ForwardPass(MeshPipelines& pipelines)
			: m_Pipelines(pipelines)
		{}

		// Clears the scene color and draws the opaque and alpha-masked surfaces; returns the triangles drawn.
		[[nodiscard]] Result<uint64_t> ExecuteOpaque(const SceneFrame& frame);
		// Blends the blended surfaces over what is there (after the background).
		[[nodiscard]] Result<uint64_t> ExecuteTransparent(const SceneFrame& frame);

	private:
		MeshPipelines& m_Pipelines;
	};
}
