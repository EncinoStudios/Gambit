#include "gbpch.h"

#include "Gambit/Renderer/EnvironmentBaker.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"

#include <bit>

namespace Gambit
{
	namespace
	{
		constexpr uint32_t GroupSize = 8;
		constexpr uint32_t CubeFaces = 6;
		// Every level has a quarter of the texels of the one before and a wider lobe, which needs more samples before a
		// small sun adds up to its energy: four times as many cost the same.
		constexpr uint32_t FirstLobeSamples = 64;
		constexpr uint32_t MaxLobeSamples = 4096;

		struct EquirectConstants
		{
			uint32_t Samples = 1;
		};

		struct PrefilterConstants
		{
			float Roughness = 0.0f;
			uint32_t SampleCount = 1;
			float SourceSize = 1.0f;
		};

		nvrhi::TextureSubresourceSet Level(uint32_t level)
		{
			return nvrhi::TextureSubresourceSet(level, 1, 0, CubeFaces);
		}

		// A level of a cubemap as the storage image the shaders write.
		nvrhi::BindingSetItem OutputLevel(uint32_t slot, nvrhi::ITexture* cube, uint32_t level)
		{
			return nvrhi::BindingSetItem::Texture_UAV(
				slot, cube, EnvironmentBaker::CubeFormat, Level(level), nvrhi::TextureDimension::Texture2DArray);
		}
	}

	EnvironmentBaker::EnvironmentBaker(GraphicsDevice& device)
		: m_Device(device)
	{
		const auto makeLayout = [&](std::initializer_list<nvrhi::BindingLayoutItem> items) {
			Result<nvrhi::BindingLayoutHandle> layout =
				CreateBindingLayout(device, MakeBindingLayoutDesc(nvrhi::ShaderType::Compute, 0, items));
			GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
			return *layout;
		};
		m_EquirectLayout = makeLayout({ nvrhi::BindingLayoutItem::Texture_SRV(0), nvrhi::BindingLayoutItem::Sampler(1),
		                                nvrhi::BindingLayoutItem::Texture_UAV(2),
		                                nvrhi::BindingLayoutItem::PushConstants(3, sizeof(EquirectConstants)) });
		m_DownsampleLayout =
			makeLayout({ nvrhi::BindingLayoutItem::Texture_SRV(0), nvrhi::BindingLayoutItem::Texture_UAV(1) });
		m_PrefilterLayout = makeLayout({ nvrhi::BindingLayoutItem::Texture_SRV(0), nvrhi::BindingLayoutItem::Sampler(1),
		                                 nvrhi::BindingLayoutItem::Texture_UAV(2),
		                                 nvrhi::BindingLayoutItem::PushConstants(3, sizeof(PrefilterConstants)) });

		nvrhi::IDevice& nvrhiDevice = *device.GetNvrhiDevice();
		m_EquirectSampler = nvrhiDevice.createSampler(nvrhi::SamplerDesc()
		                                                  .setAllFilters(true)
		                                                  .setAddressU(nvrhi::SamplerAddressMode::Repeat)
		                                                  .setAddressV(nvrhi::SamplerAddressMode::ClampToEdge));
		m_CubeSampler = nvrhiDevice.createSampler(
			nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::ClampToEdge));
		GB_CORE_VERIFY(m_EquirectSampler != nullptr && m_CubeSampler != nullptr, "NVRHI could not create a sampler");
	}

	Result<nvrhi::ComputePipelineHandle>
	EnvironmentBaker::CreatePipeline(const char* shader, nvrhi::IBindingLayout* layout)
	{
		const std::array<nvrhi::BindingLayoutHandle, 1> layouts = { layout };
		return CreateComputePipeline(m_Device, shader, layouts);
	}

	nvrhi::TextureHandle EnvironmentBaker::CreateCube(uint32_t size, uint32_t levels, const char* name)
	{
		return m_Device.GetNvrhiDevice()->createTexture(nvrhi::TextureDesc()
		                                                    .setDimension(nvrhi::TextureDimension::TextureCube)
		                                                    .setWidth(size)
		                                                    .setHeight(size)
		                                                    .setArraySize(CubeFaces)
		                                                    .setMipLevels(levels)
		                                                    .setFormat(CubeFormat)
		                                                    .setIsUAV(true)
		                                                    .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                                    .setKeepInitialState(true)
		                                                    .setDebugName(name));
	}

	Result<void> EnvironmentBaker::Dispatch(
		nvrhi::ICommandList& commandList, nvrhi::IComputePipeline* pipeline, const nvrhi::BindingSetDesc& bindings,
		nvrhi::IBindingLayout* layout, uint32_t size, const void* constants, size_t constantSize)
	{
		const nvrhi::BindingSetHandle set = m_Device.GetNvrhiDevice()->createBindingSet(bindings, layout);
		if (!set)
		{
			return Error("NVRHI could not create an environment binding set (see the log)");
		}
		commandList.setComputeState(nvrhi::ComputeState().setPipeline(pipeline).addBindingSet(set));
		if (constantSize != 0)
		{
			commandList.setPushConstants(constants, constantSize);
		}
		const uint32_t groups = (size + GroupSize - 1) / GroupSize;
		commandList.dispatch(groups, groups, CubeFaces);
		return {};
	}

	Result<GpuEnvironment> EnvironmentBaker::Bake(nvrhi::ICommandList& commandList, const EnvironmentMap& environment)
	{
		const auto pipeline = [&](nvrhi::ComputePipelineHandle& handle, const char* shader,
		                          nvrhi::IBindingLayout* layout) -> Result<void> {
			if (!handle)
			{
				Result<nvrhi::ComputePipelineHandle> created = CreatePipeline(shader, layout);
				if (!created)
				{
					return created.GetError();
				}
				handle = *created;
			}
			return {};
		};
		if (Result<void> made = pipeline(m_EquirectPipeline, "EquirectToCube.comp", m_EquirectLayout); !made)
		{
			return made.GetError();
		}
		if (Result<void> made = pipeline(m_DownsamplePipeline, "DownsampleCube.comp", m_DownsampleLayout); !made)
		{
			return made.GetError();
		}
		if (Result<void> made = pipeline(m_PrefilterPipeline, "PrefilterEnvironment.comp", m_PrefilterLayout); !made)
		{
			return made.GetError();
		}

		const Image& image = environment.GetImage();
		const uint32_t size = environment.GetSettings().CubeSize;
		const uint32_t maxTexture = m_Device.GetInfo().Limits.MaxTextureDimension2D;
		if (image.GetWidth() > maxTexture || image.GetHeight() > maxTexture || size > maxTexture)
		{
			return Error::Format("the GPU supports at most {} texels per side", maxTexture);
		}
		const uint32_t sourceLevels = static_cast<uint32_t>(std::bit_width(size));

		nvrhi::IDevice& device = *m_Device.GetNvrhiDevice();
		const nvrhi::TextureHandle equirect =
			device.createTexture(nvrhi::TextureDesc()
		                             .setWidth(image.GetWidth())
		                             .setHeight(image.GetHeight())
		                             .setFormat(nvrhi::Format::RGBA16_FLOAT)
		                             .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                             .setKeepInitialState(true)
		                             .setDebugName("Environment equirect"));
		const nvrhi::TextureHandle source = CreateCube(size, sourceLevels, "Environment cube");
		GpuEnvironment result;
		result.CubeSize = size;
		result.LevelCount = std::min(PrefilterLevels, sourceLevels);
		result.Radiance = CreateCube(size, result.LevelCount, "Environment prefiltered cube");
		result.Irradiance = environment.GetIrradiance();
		if (!equirect || !source || !result.Radiance)
		{
			return Error("NVRHI could not create the environment textures (see the log)");
		}
		const Image half = ConvertImage(image, ImageFormat::RGBA16F);
		commandList.writeTexture(equirect, 0, 0, half.GetPixels().data(), half.GetRowPitch());

		// About one sample per source texel, however small the cube, so that none (the sun may be a single one) is
		// missed: a face covers a quarter of the image's width and half its height.
		const uint32_t texelsAcross = std::max(image.GetWidth(), 2 * image.GetHeight());
		const uint32_t samples = std::max((texelsAcross + 4 * size - 1) / (4 * size), 1u);
		const EquirectConstants equirectConstants{ samples };
		nvrhi::BindingSetDesc bindings;
		bindings.addItem(nvrhi::BindingSetItem::Texture_SRV(0, equirect))
			.addItem(nvrhi::BindingSetItem::Sampler(1, m_EquirectSampler))
			.addItem(OutputLevel(2, source, 0))
			.addItem(nvrhi::BindingSetItem::PushConstants(3, sizeof(EquirectConstants)));
		if (Result<void> done = Dispatch(
				commandList, m_EquirectPipeline, bindings, m_EquirectLayout, size, &equirectConstants,
				sizeof(equirectConstants));
		    !done)
		{
			return done.GetError();
		}
		for (uint32_t level = 1; level < sourceLevels; ++level)
		{
			nvrhi::BindingSetDesc downsample;
			downsample
				.addItem(nvrhi::BindingSetItem::Texture_SRV(
					0, source, CubeFormat, Level(level - 1), nvrhi::TextureDimension::Texture2DArray))
				.addItem(OutputLevel(1, source, level));
			if (Result<void> done = Dispatch(
					commandList, m_DownsamplePipeline, downsample, m_DownsampleLayout, size >> level, nullptr, 0);
			    !done)
			{
				return done.GetError();
			}
		}
		for (uint32_t level = 0; level < result.LevelCount; ++level)
		{
			PrefilterConstants constants;
			constants.Roughness =
				result.LevelCount > 1 ? static_cast<float>(level) / static_cast<float>(result.LevelCount - 1) : 0.0f;
			constants.SampleCount =
				std::min(FirstLobeSamples << (2 * (std::max(level, 1u) - 1)), uint32_t{ MaxLobeSamples });
			constants.SourceSize = static_cast<float>(size);
			nvrhi::BindingSetDesc prefilter;
			prefilter.addItem(nvrhi::BindingSetItem::Texture_SRV(0, source))
				.addItem(nvrhi::BindingSetItem::Sampler(1, m_CubeSampler))
				.addItem(OutputLevel(2, result.Radiance, level))
				.addItem(nvrhi::BindingSetItem::PushConstants(3, sizeof(PrefilterConstants)));
			if (Result<void> done = Dispatch(
					commandList, m_PrefilterPipeline, prefilter, m_PrefilterLayout, size >> level, &constants,
					sizeof(constants));
			    !done)
			{
				return done.GetError();
			}
		}
		return result;
	}

	Result<nvrhi::TextureHandle> EnvironmentBaker::CreateBrdfLut(nvrhi::ICommandList& commandList)
	{
		nvrhi::IDevice& device = *m_Device.GetNvrhiDevice();
		const nvrhi::TextureHandle lut =
			device.createTexture(nvrhi::TextureDesc()
		                             .setWidth(BrdfLutSize)
		                             .setHeight(BrdfLutSize)
		                             .setFormat(BrdfLutFormat)
		                             .setIsRenderTarget(true)
		                             .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                             .setKeepInitialState(true)
		                             .setDebugName("BRDF table"));
		if (!lut)
		{
			return Error("NVRHI could not create the BRDF table (see the log)");
		}
		const nvrhi::FramebufferHandle framebuffer =
			device.createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(lut));
		if (!framebuffer)
		{
			return Error("NVRHI could not create the BRDF table's framebuffer (see the log)");
		}
		Result<nvrhi::GraphicsPipelineHandle> pipeline =
			CreateFullscreenPipeline(m_Device, "BrdfLut.frag", framebuffer->getFramebufferInfo(), {});
		if (!pipeline)
		{
			return pipeline.GetError();
		}
		DrawFullscreenTriangle(commandList, MakeGraphicsState(*pipeline, framebuffer));
		return lut;
	}
}
