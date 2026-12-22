#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Renderer/EnvironmentMap.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <cstdint>

namespace Gambit
{
	class GraphicsDevice;

	// An environment on the GPU (D-048): the specular prefiltered cubemap, whose level 0 is the environment itself and
	// whose last level is roughness 1, and the diffuse irradiance.
	struct GpuEnvironment
	{
		nvrhi::TextureHandle Radiance; // RGBA16F cubemap, resting in the shader-resource state
		uint32_t CubeSize = 0;
		uint32_t LevelCount = 1; // level n is prefiltered for roughness n / (LevelCount - 1)
		IrradianceSH9 Irradiance{};
	};

	// Turns environments into what shading needs, with compute shaders: the equirectangular image into a cubemap with a
	// mip chain, and that into the prefiltered levels. It also makes the BRDF table every environment shares. Each call
	// records into the command list it is given. Not thread safe; release it before the device.
	class EnvironmentBaker
	{
	public:
		static constexpr uint32_t PrefilterLevels = 6;
		static constexpr uint32_t BrdfLutSize = 256;
		static constexpr nvrhi::Format CubeFormat = nvrhi::Format::RGBA16_FLOAT;
		static constexpr nvrhi::Format BrdfLutFormat = nvrhi::Format::RG16_FLOAT;

		explicit EnvironmentBaker(GraphicsDevice& device);

		[[nodiscard]] Result<GpuEnvironment> Bake(nvrhi::ICommandList& commandList, const EnvironmentMap& environment);
		// The split-sum table: x = NoV, y = perceptual roughness (texel centres at (i + 0.5) / BrdfLutSize), RG =
		// the factors of f0 * R + G.
		[[nodiscard]] Result<nvrhi::TextureHandle> CreateBrdfLut(nvrhi::ICommandList& commandList);

	private:
		[[nodiscard]] Result<nvrhi::ComputePipelineHandle>
		CreatePipeline(const char* shader, nvrhi::IBindingLayout* layout);
		[[nodiscard]] nvrhi::TextureHandle CreateCube(uint32_t size, uint32_t levels, const char* name);
		// Runs `pipeline` over the six faces of level `level` of `output`, whose faces are `size` texels wide.
		[[nodiscard]] Result<void> Dispatch(
			nvrhi::ICommandList& commandList, nvrhi::IComputePipeline* pipeline, const nvrhi::BindingSetDesc& bindings,
			nvrhi::IBindingLayout* layout, uint32_t size, const void* constants, size_t constantSize);

		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_EquirectLayout;
		nvrhi::BindingLayoutHandle m_DownsampleLayout;
		nvrhi::BindingLayoutHandle m_PrefilterLayout;
		nvrhi::ComputePipelineHandle m_EquirectPipeline;
		nvrhi::ComputePipelineHandle m_DownsamplePipeline;
		nvrhi::ComputePipelineHandle m_PrefilterPipeline;
		nvrhi::SamplerHandle m_EquirectSampler;
		nvrhi::SamplerHandle m_CubeSampler;
	};
}
