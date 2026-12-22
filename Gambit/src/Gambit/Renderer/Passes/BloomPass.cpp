#include "gbpch.h"

#include "Gambit/Renderer/Passes/BloomPass.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"

#include <bit>

namespace Gambit
{
	namespace
	{
		constexpr nvrhi::Format BloomFormat = nvrhi::Format::RGBA16_FLOAT;

		struct DownConstants
		{
			uint32_t First = 0;
			float PreExposureEV100 = 0.0f;
		};

		struct UpConstants
		{
			float LevelShare = 1.0f; // of the level itself in the average of it and all smaller ones
		};
	}

	nvrhi::ITexture* BloomChain::GetResult() const
	{
		return Up.empty() ? Down.front().Texture : Up.front().Texture;
	}

	BloomPass::BloomPass(GraphicsDevice& device)
		: m_Device(device)
	{
		const auto makeLayout = [&](std::initializer_list<nvrhi::BindingLayoutItem> items) {
			Result<nvrhi::BindingLayoutHandle> layout =
				CreateBindingLayout(device, MakeBindingLayoutDesc(nvrhi::ShaderType::Pixel, 0, items));
			GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
			return *layout;
		};
		m_DownLayout = makeLayout({ nvrhi::BindingLayoutItem::Texture_SRV(0), nvrhi::BindingLayoutItem::Sampler(1),
		                            nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2),
		                            nvrhi::BindingLayoutItem::PushConstants(3, sizeof(DownConstants)) });
		m_UpLayout = makeLayout({ nvrhi::BindingLayoutItem::Texture_SRV(0), nvrhi::BindingLayoutItem::Sampler(1),
		                          nvrhi::BindingLayoutItem::Texture_SRV(2),
		                          nvrhi::BindingLayoutItem::PushConstants(3, sizeof(UpConstants)) });
		m_Sampler = device.GetNvrhiDevice()->createSampler(
			nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::ClampToEdge));
		GB_CORE_VERIFY(m_Sampler != nullptr, "NVRHI could not create a sampler");
	}

	Result<BloomChain::Level> BloomPass::CreateLevel(uint32_t width, uint32_t height)
	{
		nvrhi::IDevice& device = *m_Device.GetNvrhiDevice();
		BloomChain::Level level;
		level.Texture = device.createTexture(nvrhi::TextureDesc()
		                                         .setWidth(width)
		                                         .setHeight(height)
		                                         .setFormat(BloomFormat)
		                                         .setIsRenderTarget(true)
		                                         .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                         .setKeepInitialState(true)
		                                         .setDebugName("Bloom"));
		if (!level.Texture)
		{
			return Error("NVRHI could not create a bloom texture (see the log)");
		}
		level.Framebuffer = device.createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(level.Texture));
		if (!level.Framebuffer)
		{
			return Error("NVRHI could not create a bloom framebuffer (see the log)");
		}
		return level;
	}

	Result<BloomChain> BloomPass::CreateChain(nvrhi::ITexture* sceneColor, nvrhi::IBuffer* exposure)
	{
		const uint32_t width = sceneColor->getDesc().width;
		const uint32_t height = sceneColor->getDesc().height;
		// Down to levels a few texels across.
		const auto halvings = static_cast<uint32_t>(std::bit_width(std::min(width, height)));
		const uint32_t count = std::clamp(halvings, 3u, MaxLevels + 2) - 2;

		BloomChain chain;
		for (uint32_t index = 0; index < count; ++index)
		{
			Result<BloomChain::Level> level =
				CreateLevel(std::max(width >> (index + 1), 1u), std::max(height >> (index + 1), 1u));
			if (!level)
			{
				return level.GetError();
			}
			Result<nvrhi::BindingSetHandle> bindings = CreateBindingSet(
				m_Device, m_DownLayout,
				{ nvrhi::BindingSetItem::Texture_SRV(0, index == 0 ? sceneColor : chain.Down.back().Texture.Get()),
			      nvrhi::BindingSetItem::Sampler(1, m_Sampler),
			      nvrhi::BindingSetItem::StructuredBuffer_SRV(2, exposure),
			      nvrhi::BindingSetItem::PushConstants(3, sizeof(DownConstants)) });
			if (!bindings)
			{
				return bindings.GetError();
			}
			level->Bindings = *bindings;
			chain.Down.push_back(std::move(*level));
		}
		chain.Up.resize(count - 1);
		for (uint32_t index = count - 1; index-- > 0;)
		{
			const nvrhi::TextureDesc& desc = chain.Down[index].Texture->getDesc();
			Result<BloomChain::Level> level = CreateLevel(desc.width, desc.height);
			if (!level)
			{
				return level.GetError();
			}
			nvrhi::ITexture* smaller =
				index + 1 == count - 1 ? chain.Down[index + 1].Texture.Get() : chain.Up[index + 1].Texture.Get();
			Result<nvrhi::BindingSetHandle> bindings = CreateBindingSet(
				m_Device, m_UpLayout,
				{ nvrhi::BindingSetItem::Texture_SRV(0, smaller), nvrhi::BindingSetItem::Sampler(1, m_Sampler),
			      nvrhi::BindingSetItem::Texture_SRV(2, chain.Down[index].Texture),
			      nvrhi::BindingSetItem::PushConstants(3, sizeof(UpConstants)) });
			if (!bindings)
			{
				return bindings.GetError();
			}
			level->Bindings = *bindings;
			chain.Up[index] = std::move(*level);
		}
		return chain;
	}

	Result<void> BloomPass::Execute(nvrhi::ICommandList& commandList, const BloomChain& chain, float preExposureEV100)
	{
		const auto pipeline = [this](
								  nvrhi::GraphicsPipelineHandle& handle, const char* shader,
								  const BloomChain::Level& level, nvrhi::IBindingLayout* layout) -> Result<void> {
			if (!handle)
			{
				const std::array<nvrhi::BindingLayoutHandle, 1> layouts = { layout };
				Result<nvrhi::GraphicsPipelineHandle> created =
					CreateFullscreenPipeline(m_Device, shader, level.Framebuffer->getFramebufferInfo(), layouts);
				if (!created)
				{
					return created.GetError();
				}
				handle = *created;
			}
			return {};
		};
		if (Result<void> made = pipeline(m_DownPipeline, "BloomDownsample.frag", chain.Down.front(), m_DownLayout);
		    !made)
		{
			return made.GetError();
		}
		if (Result<void> made = pipeline(m_UpPipeline, "BloomUpsample.frag", chain.Down.front(), m_UpLayout); !made)
		{
			return made.GetError();
		}
		for (size_t index = 0; index < chain.Down.size(); ++index)
		{
			const BloomChain::Level& level = chain.Down[index];
			const DownConstants constants{ index == 0 ? 1u : 0u, preExposureEV100 };
			DrawFullscreenTriangle(
				commandList, MakeGraphicsState(m_DownPipeline, level.Framebuffer).addBindingSet(level.Bindings),
				std::as_bytes(std::span(&constants, 1)));
		}
		for (size_t index = chain.Up.size(); index-- > 0;)
		{
			const BloomChain::Level& level = chain.Up[index];
			const UpConstants constants{ 1.0f / static_cast<float>(chain.Down.size() - index) };
			DrawFullscreenTriangle(
				commandList, MakeGraphicsState(m_UpPipeline, level.Framebuffer).addBindingSet(level.Bindings),
				std::as_bytes(std::span(&constants, 1)));
		}
		return {};
	}
}
