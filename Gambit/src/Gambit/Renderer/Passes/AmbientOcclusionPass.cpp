#include "gbpch.h"

#include "Gambit/Renderer/Passes/AmbientOcclusionPass.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"

namespace Gambit
{
	namespace
	{
		constexpr nvrhi::Format OcclusionFormat = nvrhi::Format::RG16_FLOAT;

		struct GtaoConstants
		{
			glm::mat4 ViewFromClip{ 1.0f };
			glm::vec4 Params{ 0.0f };
			glm::uvec4 Counts{ 0 };
		};
		struct BlurConstants
		{
			glm::ivec2 Direction{ 0 };
			int32_t Radius = 0;
			float Tolerance = 0.0f;
			float ViewHeight = 0.0f;
		};
		struct UpsampleConstants
		{
			glm::mat4 ViewFromClip{ 1.0f };
			float Tolerance = 0.0f;
			float ViewHeight = 0.0f;
		};
		static_assert(sizeof(GtaoConstants) <= 128);

		nvrhi::BindingLayoutHandle MakeLayout(GraphicsDevice& device, uint32_t textures, size_t pushSize)
		{
			nvrhi::BindingLayoutDesc desc = MakeBindingLayoutDesc(
				nvrhi::ShaderType::Pixel, 0,
				{ nvrhi::BindingLayoutItem::PushConstants(2, static_cast<uint32_t>(pushSize)) });
			for (uint32_t slot = 0; slot < textures; ++slot)
			{
				desc.addItem(nvrhi::BindingLayoutItem::Texture_SRV(slot));
			}
			Result<nvrhi::BindingLayoutHandle> layout = CreateBindingLayout(device, desc);
			GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
			return *layout;
		}
	}

	AmbientOcclusionPass::AmbientOcclusionPass(GraphicsDevice& device)
		: m_Device(device),
		  m_GtaoLayout(MakeLayout(device, 2, sizeof(GtaoConstants))),
		  m_BlurLayout(MakeLayout(device, 1, sizeof(BlurConstants))),
		  m_UpsampleLayout(MakeLayout(device, 2, sizeof(UpsampleConstants)))
	{}

	Result<OcclusionChain> AmbientOcclusionPass::CreateChain(
		nvrhi::ITexture* depth, nvrhi::ITexture* normals, glm::uvec2 size, bool halfResolution)
	{
		nvrhi::IDevice& device = *m_Device.GetNvrhiDevice();
		OcclusionChain chain;
		chain.Size = size;
		chain.HalfResolution = halfResolution;
		const glm::uvec2 low = halfResolution ? (size + 1u) / 2u : size;
		const auto create = [&](OcclusionChain::Target& target, glm::uvec2 extent, const char* name) {
			target.Texture = device.createTexture(nvrhi::TextureDesc()
			                                          .setWidth(extent.x)
			                                          .setHeight(extent.y)
			                                          .setFormat(OcclusionFormat)
			                                          .setIsRenderTarget(true)
			                                          .setInitialState(nvrhi::ResourceStates::ShaderResource)
			                                          .setKeepInitialState(true)
			                                          .setDebugName(name));
			if (target.Texture)
			{
				target.Framebuffer =
					device.createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(target.Texture));
			}
			return target.Framebuffer != nullptr;
		};
		if (!create(chain.Raw, low, "Ambient occlusion") || !create(chain.Across, low, "Ambient occlusion blur")
		    || !create(chain.Blurred, low, "Ambient occlusion blurred")
		    || (halfResolution && !create(chain.Upsampled, size, "Ambient occlusion upsampled")))
		{
			return Error::Format("NVRHI could not create the {}x{} occlusion targets (see the log)", size.x, size.y);
		}

		const auto bind = [&](nvrhi::BindingSetHandle& bindings, nvrhi::IBindingLayout* layout,
		                      std::initializer_list<nvrhi::BindingSetItem> items) -> Result<void> {
			Result<nvrhi::BindingSetHandle> set = CreateBindingSet(m_Device, layout, items);
			if (!set)
			{
				return set.GetError();
			}
			bindings = *set;
			return {};
		};
		using Item = nvrhi::BindingSetItem;
		Result<void> bound = bind(
			chain.GtaoBindings, m_GtaoLayout,
			{ Item::PushConstants(2, sizeof(GtaoConstants)), Item::Texture_SRV(0, depth),
		      Item::Texture_SRV(1, normals) });
		if (bound)
		{
			bound = bind(
				chain.AcrossBindings, m_BlurLayout,
				{ Item::PushConstants(2, sizeof(BlurConstants)), Item::Texture_SRV(0, chain.Raw.Texture) });
		}
		if (bound)
		{
			bound = bind(
				chain.DownBindings, m_BlurLayout,
				{ Item::PushConstants(2, sizeof(BlurConstants)), Item::Texture_SRV(0, chain.Across.Texture) });
		}
		if (bound && halfResolution)
		{
			bound = bind(
				chain.UpsampleBindings, m_UpsampleLayout,
				{ Item::PushConstants(2, sizeof(UpsampleConstants)), Item::Texture_SRV(0, chain.Blurred.Texture),
			      Item::Texture_SRV(1, depth) });
		}
		if (!bound)
		{
			return bound.GetError();
		}
		return chain;
	}

	Result<void> AmbientOcclusionPass::Execute(
		nvrhi::ICommandList& commandList, const OcclusionChain& chain, const AmbientOcclusionSettings& settings,
		const glm::mat4& projection)
	{
		const auto draw = [&](nvrhi::GraphicsPipelineHandle& pipeline, const char* shader,
		                      nvrhi::IBindingLayout* layout, const OcclusionChain::Target& target,
		                      nvrhi::IBindingSet* bindings, std::span<const std::byte> constants) -> Result<void> {
			if (!pipeline)
			{
				const std::array layouts = { nvrhi::BindingLayoutHandle(layout) };
				Result<nvrhi::GraphicsPipelineHandle> created =
					CreateFullscreenPipeline(m_Device, shader, target.Framebuffer->getFramebufferInfo(), layouts);
				if (!created)
				{
					return created.GetError();
				}
				pipeline = *created;
			}
			DrawFullscreenTriangle(
				commandList, MakeGraphicsState(pipeline, target.Framebuffer).addBindingSet(bindings), constants);
			return {};
		};

		const glm::mat4 viewFromClip = glm::inverse(projection);
		GtaoConstants gtao;
		gtao.ViewFromClip = viewFromClip;
		// Pixels of the depth buffer per world unit, at distance 1 for a perspective view.
		const float pixelsPerUnit = 0.5f * std::abs(projection[1][1]) * static_cast<float>(chain.Size.y);
		gtao.Params = glm::vec4(settings.Radius, settings.Intensity, settings.Falloff, pixelsPerUnit);
		const bool perspective = projection[2][3] != 0.0f;
		gtao.Counts =
			glm::uvec4(settings.Slices, settings.Steps, chain.HalfResolution ? 2u : 1u, perspective ? 1u : 0u);
		const float viewHeight = perspective ? 0.0f : 2.0f / std::max(std::abs(projection[1][1]), 1e-9f);
		Result<void> result =
			draw(m_Gtao, "GTAO.frag", m_GtaoLayout, chain.Raw, chain.GtaoBindings, std::as_bytes(std::span(&gtao, 1)));

		BlurConstants blur;
		blur.Radius = static_cast<int32_t>(settings.BlurRadius);
		blur.Tolerance = settings.BlurTolerance;
		blur.ViewHeight = viewHeight;
		blur.Direction = { 1, 0 };
		if (result)
		{
			result = draw(
				m_Blur, "AOBlur.frag", m_BlurLayout, chain.Across, chain.AcrossBindings,
				std::as_bytes(std::span(&blur, 1)));
		}
		blur.Direction = { 0, 1 };
		if (result)
		{
			result = draw(
				m_Blur, "AOBlur.frag", m_BlurLayout, chain.Blurred, chain.DownBindings,
				std::as_bytes(std::span(&blur, 1)));
		}
		if (result && chain.HalfResolution)
		{
			const UpsampleConstants upsample{ viewFromClip, settings.BlurTolerance, viewHeight };
			result = draw(
				m_Upsample, "AOUpsample.frag", m_UpsampleLayout, chain.Upsampled, chain.UpsampleBindings,
				std::as_bytes(std::span(&upsample, 1)));
		}
		return result;
	}
}
