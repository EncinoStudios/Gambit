#pragma once

#include "Gambit/Core/Result.h"

#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <vector>

namespace Gambit
{
	class GraphicsDevice;

	// The bloom of one view: a chain of half-size levels down and back up.
	struct BloomChain
	{
		struct Level
		{
			nvrhi::TextureHandle Texture;
			nvrhi::FramebufferHandle Framebuffer;
			nvrhi::BindingSetHandle Bindings; // of the pass that writes this level
		};
		std::vector<Level> Down; // Down[0] is half the scene's size
		std::vector<Level> Up;   // one level fewer: the smallest level is its own result

		// The result, the size of Down[0]: the average of every level's blur of the picture.
		[[nodiscard]] nvrhi::ITexture* GetResult() const;
		[[nodiscard]] uint32_t GetLevelCount() const { return static_cast<uint32_t>(Down.size()); }
	};

	// Bloom without a threshold (Jimenez, "Next Generation Post Processing in Call of Duty: Advanced Warfare"): the
	// scene is blurred by repeated 13-tap downsampling and 3x3 tent upsampling, and every level counts equally, so a
	// uniform picture stays as it is. The first downsample weighs its five groups by 1 / (1 + luminance) as exposed,
	// which keeps single very bright pixels from flickering. Inputs: the HDR scene color and the exposure buffer.
	class BloomPass
	{
	public:
		static constexpr uint32_t MaxLevels = 6;

		explicit BloomPass(GraphicsDevice& device);

		[[nodiscard]] Result<BloomChain> CreateChain(nvrhi::ITexture* sceneColor, nvrhi::IBuffer* exposure);
		[[nodiscard]] Result<void>
		Execute(nvrhi::ICommandList& commandList, const BloomChain& chain, float preExposureEV100);

	private:
		[[nodiscard]] Result<BloomChain::Level> CreateLevel(uint32_t width, uint32_t height);

		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_DownLayout;
		nvrhi::BindingLayoutHandle m_UpLayout;
		nvrhi::GraphicsPipelineHandle m_DownPipeline; // made on first use
		nvrhi::GraphicsPipelineHandle m_UpPipeline;
		nvrhi::SamplerHandle m_Sampler;
	};
}
