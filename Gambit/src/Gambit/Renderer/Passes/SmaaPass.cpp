#include "gbpch.h"

#include "Gambit/Renderer/Passes/SmaaPass.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"
#include "Gambit/Renderer/Passes/TonemapPass.h"

#include <AreaTex.h>
#include <SearchTex.h>

namespace Gambit
{
	namespace
	{
		struct SmaaConstants
		{
			glm::vec4 Metrics{ 0.0f };
			uint32_t Flags = 0;
		};

		// The bits of SmaaConstants::Flags (SMAACommon.glsl).
		constexpr uint32_t EncodeInput = 1;
		constexpr uint32_t EncodeBlended = 2;
		constexpr uint32_t StoredLinear = 4;

		constexpr uint32_t LinearSlot = 8;
		constexpr uint32_t PointSlot = 9;
		constexpr uint32_t ConstantSlot = 10;

		nvrhi::BindingLayoutHandle MakeLayout(GraphicsDevice& device, uint32_t textures)
		{
			nvrhi::BindingLayoutDesc desc = MakeBindingLayoutDesc(
				nvrhi::ShaderType::Pixel, 0,
				{ nvrhi::BindingLayoutItem::Sampler(LinearSlot), nvrhi::BindingLayoutItem::Sampler(PointSlot),
			      nvrhi::BindingLayoutItem::PushConstants(ConstantSlot, sizeof(SmaaConstants)) });
			for (uint32_t slot = 0; slot < textures; ++slot)
			{
				desc.addItem(nvrhi::BindingLayoutItem::Texture_SRV(slot));
			}
			Result<nvrhi::BindingLayoutHandle> layout = CreateBindingLayout(device, desc);
			GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
			return *layout;
		}

		nvrhi::TextureHandle MakeLookup(
			nvrhi::IDevice& device, nvrhi::ICommandList& commandList, uint32_t width, uint32_t height,
			nvrhi::Format format, const unsigned char* texels, uint32_t pitch, const char* name)
		{
			nvrhi::TextureHandle texture =
				device.createTexture(nvrhi::TextureDesc()
			                             .setWidth(width)
			                             .setHeight(height)
			                             .setFormat(format)
			                             .setInitialState(nvrhi::ResourceStates::ShaderResource)
			                             .setKeepInitialState(true)
			                             .setDebugName(name));
			GB_CORE_VERIFY(texture != nullptr, "NVRHI could not create the {} texture", name);
			commandList.writeTexture(texture, 0, 0, texels, pitch);
			return texture;
		}
	}

	SmaaPass::SmaaPass(GraphicsDevice& device)
		: m_Device(device),
		  m_EdgeLayout(MakeLayout(device, 1)),
		  m_WeightLayout(MakeLayout(device, 3)),
		  m_BlendLayout(MakeLayout(device, 3))
	{
		Result<nvrhi::BindingLayoutHandle> view = CreateBindingLayout(
			device, MakeBindingLayoutDesc(nvrhi::ShaderType::Pixel, 0, { nvrhi::BindingLayoutItem::Texture_SRV(0) }));
		GB_CORE_VERIFY(view.HasValue(), "{}", view.GetError().Message);
		m_ViewLayout = *view;

		nvrhi::IDevice& nvrhiDevice = *device.GetNvrhiDevice();
		const nvrhi::SamplerDesc clamped =
			nvrhi::SamplerDesc().setAllAddressModes(nvrhi::SamplerAddressMode::ClampToEdge);
		m_LinearSampler = nvrhiDevice.createSampler(nvrhi::SamplerDesc(clamped).setAllFilters(true));
		m_PointSampler = nvrhiDevice.createSampler(nvrhi::SamplerDesc(clamped).setAllFilters(false));
		GB_CORE_VERIFY(m_LinearSampler && m_PointSampler, "NVRHI could not create the SMAA samplers");

		// The lookup textures of the reference are data: no sRGB, no mips.
		nvrhi::CommandListHandle commandList = nvrhiDevice.createCommandList();
		GB_CORE_VERIFY(commandList != nullptr, "NVRHI could not create a command list");
		commandList->open();
		m_Area = MakeLookup(
			nvrhiDevice, *commandList, AREATEX_WIDTH, AREATEX_HEIGHT, nvrhi::Format::RG8_UNORM, areaTexBytes,
			AREATEX_PITCH, "SMAA area");
		m_Search = MakeLookup(
			nvrhiDevice, *commandList, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, nvrhi::Format::R8_UNORM, searchTexBytes,
			SEARCHTEX_PITCH, "SMAA search");
		commandList->close();
		nvrhiDevice.executeCommandList(commandList);
	}

	Result<SmaaChain> SmaaPass::CreateChain(glm::uvec2 size, nvrhi::Format targetFormat)
	{
		using Format = nvrhi::Format;
		SmaaChain chain;
		chain.Size = size;
		chain.TargetFormat = targetFormat;

		const bool srgb8 = targetFormat == Format::SRGBA8_UNORM || targetFormat == Format::SBGRA8_UNORM;
		const bool unorm8 = targetFormat == Format::RGBA8_UNORM || targetFormat == Format::BGRA8_UNORM;
		const bool isFloat = nvrhi::getFormatInfo(targetFormat).kind == nvrhi::FormatKind::Float;
		// Another format of normalized values is served through linear floats.
		const Format colorFormat = srgb8 ? Format::SRGBA8_UNORM
			: unorm8                     ? Format::RGBA8_UNORM
			: isFloat                    ? targetFormat
										 : Format::RGBA16_FLOAT;
		const Format linearView = srgb8 || unorm8 ? Format::SRGBA8_UNORM : colorFormat;
		const Format encodedView = srgb8 || unorm8 ? Format::RGBA8_UNORM : colorFormat;
		const Format storedView = unorm8 ? encodedView : linearView;
		chain.EdgeFlags = srgb8 || unorm8 ? 0 : EncodeInput;
		chain.BlendFlags =
			(TonemapPass::NeedsSrgbEncoding(targetFormat) ? EncodeBlended : 0) | (unorm8 ? 0 : StoredLinear);

		nvrhi::IDevice& device = *m_Device.GetNvrhiDevice();
		const auto create = [&](nvrhi::TextureHandle& texture, nvrhi::FramebufferHandle& framebuffer, Format format,
		                        bool typeless, const char* name) {
			texture = device.createTexture(nvrhi::TextureDesc()
			                                   .setWidth(size.x)
			                                   .setHeight(size.y)
			                                   .setFormat(format)
			                                   .setIsTypeless(typeless)
			                                   .setIsRenderTarget(true)
			                                   .setInitialState(nvrhi::ResourceStates::ShaderResource)
			                                   .setKeepInitialState(true)
			                                   .setDebugName(name));
			if (texture)
			{
				framebuffer = device.createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(texture));
			}
			return framebuffer != nullptr;
		};
		if (!create(chain.Color, chain.ColorFramebuffer, colorFormat, srgb8 || unorm8, "SMAA color")
		    || !create(chain.Edges, chain.EdgesFramebuffer, Format::RG8_UNORM, false, "SMAA edges")
		    || !create(chain.Weights, chain.WeightsFramebuffer, Format::RGBA8_UNORM, false, "SMAA weights"))
		{
			return Error::Format(
				"NVRHI could not create the {}x{} anti-aliasing targets (see the log)", size.x, size.y);
		}

		using Item = nvrhi::BindingSetItem;
		const auto bind = [&](nvrhi::BindingSetHandle& bindings, nvrhi::IBindingLayout* layout,
		                      std::initializer_list<Item> items) -> Result<void> {
			Result<nvrhi::BindingSetHandle> set = CreateBindingSet(m_Device, layout, items);
			if (!set)
			{
				return set.GetError();
			}
			bindings = *set;
			return {};
		};
		const Item linear = Item::Sampler(LinearSlot, m_LinearSampler);
		const Item point = Item::Sampler(PointSlot, m_PointSampler);
		const Item constants = Item::PushConstants(ConstantSlot, sizeof(SmaaConstants));
		Result<void> bound = bind(
			chain.EdgeBindings, m_EdgeLayout,
			{ linear, point, constants, Item::Texture_SRV(0, chain.Color, encodedView) });
		if (bound)
		{
			bound = bind(
				chain.WeightBindings, m_WeightLayout,
				{ linear, point, constants, Item::Texture_SRV(0, chain.Edges), Item::Texture_SRV(1, m_Area),
			      Item::Texture_SRV(2, m_Search) });
		}
		if (bound)
		{
			bound = bind(
				chain.BlendBindings, m_BlendLayout,
				{ linear, point, constants, Item::Texture_SRV(0, chain.Color, linearView),
			      Item::Texture_SRV(1, chain.Weights), Item::Texture_SRV(2, chain.Color, storedView) });
		}
		if (bound)
		{
			bound = bind(chain.ViewBindings, m_ViewLayout, { Item::Texture_SRV(0, chain.Edges) });
		}
		if (!bound)
		{
			return bound.GetError();
		}
		return chain;
	}

	Result<void> SmaaPass::Draw(
		nvrhi::ICommandList& commandList, Pipelines& pipelines, const char* shader, nvrhi::IBindingLayout* layout,
		nvrhi::IFramebuffer* output, nvrhi::IBindingSet* bindings, const SmaaChain& chain, uint32_t flags)
	{
		const nvrhi::FramebufferInfo& info = output->getFramebufferInfo();
		auto found = std::ranges::find(pipelines, info, &Pipelines::value_type::first);
		if (found == pipelines.end())
		{
			const std::array layouts = { nvrhi::BindingLayoutHandle(layout) };
			Result<nvrhi::GraphicsPipelineHandle> created = CreateFullscreenPipeline(m_Device, shader, info, layouts);
			if (!created)
			{
				return created.GetError();
			}
			pipelines.emplace_back(info, *created);
			found = std::prev(pipelines.end());
		}
		const glm::vec2 size(chain.Size);
		const SmaaConstants constants{ glm::vec4(1.0f / size, size), flags };
		// The edges view takes no constants.
		DrawFullscreenTriangle(
			commandList, MakeGraphicsState(found->second, output).addBindingSet(bindings),
			layout == m_ViewLayout ? std::span<const std::byte>() : std::as_bytes(std::span(&constants, 1)));
		return {};
	}

	Result<void> SmaaPass::DetectEdges(nvrhi::ICommandList& commandList, const SmaaChain& chain)
	{
		// The shader writes only where it finds an edge: nothing of an earlier frame may stay.
		commandList.clearTextureFloat(chain.Edges, nvrhi::AllSubresources, nvrhi::Color(0.0f));
		return Draw(
			commandList, m_EdgePipelines, "SMAAEdges.frag", m_EdgeLayout, chain.EdgesFramebuffer, chain.EdgeBindings,
			chain, chain.EdgeFlags);
	}

	Result<void>
	SmaaPass::Resolve(nvrhi::ICommandList& commandList, const SmaaChain& chain, nvrhi::IFramebuffer* output)
	{
		Result<void> weighted = Draw(
			commandList, m_WeightPipelines, "SMAAWeights.frag", m_WeightLayout, chain.WeightsFramebuffer,
			chain.WeightBindings, chain, 0);
		if (!weighted)
		{
			return weighted;
		}
		return Draw(
			commandList, m_BlendPipelines, "SMAABlend.frag", m_BlendLayout, output, chain.BlendBindings, chain,
			chain.BlendFlags);
	}

	Result<void>
	SmaaPass::ShowEdges(nvrhi::ICommandList& commandList, const SmaaChain& chain, nvrhi::IFramebuffer* output)
	{
		return Draw(
			commandList, m_ViewPipelines, "SMAAEdgesView.frag", m_ViewLayout, output, chain.ViewBindings, chain, 0);
	}
}
