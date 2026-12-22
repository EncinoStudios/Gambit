#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Project/ProjectSettings.h"

#include <nvrhi/nvrhi.h>

#include <array>

namespace Gambit
{
	class GraphicsDevice;

	// The textures of one view's ambient occlusion, made for its size.
	struct OcclusionChain
	{
		struct Target
		{
			nvrhi::TextureHandle Texture;
			nvrhi::FramebufferHandle Framebuffer;
		};

		glm::uvec2 Size{ 0 }; // of the view
		bool HalfResolution = false;
		Target Raw;       // what GTAO computes
		Target Across;    // blurred horizontally
		Target Blurred;   // and vertically
		Target Upsampled; // at the view's size (half resolution only)
		nvrhi::BindingSetHandle GtaoBindings;
		nvrhi::BindingSetHandle AcrossBindings;
		nvrhi::BindingSetHandle DownBindings;
		nvrhi::BindingSetHandle UpsampleBindings;

		// What the forward pass reads: r the visibility, at the view's size.
		[[nodiscard]] nvrhi::ITexture* GetResult() const noexcept
		{
			return HalfResolution ? Upsampled.Texture : Blurred.Texture;
		}
	};

	// Screen-space ambient occlusion (D-069): GTAO over the depth prepass, a separable depth-aware blur and, at half
	// resolution, a depth-aware upsample. Inputs: the view's depth and view normals. Output: the chain's result.
	class AmbientOcclusionPass
	{
	public:
		explicit AmbientOcclusionPass(GraphicsDevice& device);

		[[nodiscard]] Result<OcclusionChain>
		CreateChain(nvrhi::ITexture* depth, nvrhi::ITexture* normals, glm::uvec2 size, bool halfResolution);
		// `settings` must be within its ranges.
		[[nodiscard]] Result<void> Execute(
			nvrhi::ICommandList& commandList, const OcclusionChain& chain, const AmbientOcclusionSettings& settings,
			const glm::mat4& projection);

	private:
		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_GtaoLayout;
		nvrhi::BindingLayoutHandle m_BlurLayout;
		nvrhi::BindingLayoutHandle m_UpsampleLayout;
		nvrhi::GraphicsPipelineHandle m_Gtao;
		nvrhi::GraphicsPipelineHandle m_Blur;
		nvrhi::GraphicsPipelineHandle m_Upsample;
	};
}
