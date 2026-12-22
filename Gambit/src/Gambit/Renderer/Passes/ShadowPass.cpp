#include "gbpch.h"

#include "Gambit/Renderer/Passes/ShadowPass.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"
#include "Gambit/RHI/ShaderCache.h"

namespace Gambit
{
	namespace
	{
		nvrhi::VertexAttributeDesc
		Attribute(const char* name, nvrhi::Format format, uint32_t buffer, uint32_t offset, uint32_t stride)
		{
			return nvrhi::VertexAttributeDesc()
				.setName(name)
				.setFormat(format)
				.setBufferIndex(buffer)
				.setOffset(offset)
				.setElementStride(stride);
		}
	}

	ShadowPass::ShadowPass(GraphicsDevice& device, nvrhi::IBindingLayout* materialLayout)
		: m_Device(device), m_MaterialLayout(materialLayout)
	{
		Result<nvrhi::BindingLayoutHandle> layout = CreateBindingLayout(
			device,
			MakeBindingLayoutDesc(
				nvrhi::ShaderType::Vertex, 0, { nvrhi::BindingLayoutItem::PushConstants(0, sizeof(glm::mat4)) }));
		GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
		m_PushLayout = *layout;
		Result<nvrhi::BindingSetHandle> bindings =
			CreateBindingSet(device, m_PushLayout, { nvrhi::BindingSetItem::PushConstants(0, sizeof(glm::mat4)) });
		GB_CORE_VERIFY(bindings.HasValue(), "{}", bindings.GetError().Message);
		m_PushBindings = *bindings;

		constexpr uint32_t Stride = sizeof(Gpu::VertexAttributes);
		const std::array attributes = {
			Attribute("POSITION", nvrhi::Format::RGB32_FLOAT, 0, 0, sizeof(glm::vec3)),
			Attribute("TEXCOORD0", nvrhi::Format::RG32_FLOAT, 1, offsetof(Gpu::VertexAttributes, UV0), Stride),
			Attribute("COLOR", nvrhi::Format::RGBA32_FLOAT, 1, offsetof(Gpu::VertexAttributes, Color), Stride),
		};
		const auto createInputLayout = [&](uint32_t count, const char* shaderName) {
			Result<nvrhi::ShaderHandle> shader = device.GetShaderCache().Get(shaderName);
			GB_CORE_VERIFY(shader.HasValue(), "{}", shader.GetError().Message);
			nvrhi::InputLayoutHandle inputLayout =
				device.GetNvrhiDevice()->createInputLayout(attributes.data(), count, *shader);
			GB_CORE_VERIFY(inputLayout != nullptr, "NVRHI could not create the input layout of {}", shaderName);
			return inputLayout;
		};
		m_OpaqueInputLayout = createInputLayout(1, "ShadowDepth.vert");
		m_MaskedInputLayout = createInputLayout(3, "ShadowDepthMasked.vert");

		// Something to bind before any shadow is drawn (the shaders do not sample it then).
		const Result<void> cascades = CreateMaps(m_Cascades, 1, 1, nvrhi::Format::D32, "Cascade shadow maps");
		const Result<void> local = CreateMaps(m_Local, 1, 1, nvrhi::Format::D32, "Local shadow maps");
		GB_CORE_VERIFY(cascades.HasValue() && local.HasValue(), "NVRHI could not create the empty shadow maps");
	}

	Result<void>
	ShadowPass::CreateMaps(Maps& maps, uint32_t resolution, uint32_t layers, nvrhi::Format format, const char* name)
	{
		nvrhi::IDevice& device = *m_Device.GetNvrhiDevice();
		Maps created;
		created.Resolution = resolution;
		created.Format = format;
		created.Texture = device.createTexture(nvrhi::TextureDesc()
		                                           .setDimension(nvrhi::TextureDimension::Texture2DArray)
		                                           .setWidth(resolution)
		                                           .setHeight(resolution)
		                                           .setArraySize(layers)
		                                           .setFormat(format)
		                                           .setIsRenderTarget(true)
		                                           .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                           .setKeepInitialState(true)
		                                           .setDebugName(name));
		if (!created.Texture)
		{
			return Error::Format(
				"NVRHI could not create {} of {} x {}x{} texels (see the log)", name, layers, resolution, resolution);
		}
		for (uint32_t layer = 0; layer < layers; ++layer)
		{
			created.Layers.push_back(device.createFramebuffer(nvrhi::FramebufferDesc().setDepthAttachment(
				nvrhi::FramebufferAttachment().setTexture(created.Texture).setArraySlice(layer))));
			if (!created.Layers.back())
			{
				return Error::Format("NVRHI could not create a framebuffer of {} (see the log)", name);
			}
		}
		maps = std::move(created);
		++m_Generation;
		return {};
	}

	Result<void> ShadowPass::Prepare(const ShadowMapRequirements& requirements)
	{
		const uint32_t limit = m_Device.GetInfo().Limits.MaxTextureDimension2D;
		if (requirements.Cascades > 0)
		{
			const uint32_t resolution = std::min(requirements.CascadeResolution, limit);
			if (m_Cascades.Resolution != resolution || m_Cascades.Format != requirements.CascadeFormat
			    || m_Cascades.Layers.size() != requirements.Cascades)
			{
				if (Result<void> made = CreateMaps(
						m_Cascades, resolution, requirements.Cascades, requirements.CascadeFormat,
						"Cascade shadow maps");
				    !made)
				{
					return made.GetError();
				}
			}
		}
		if (requirements.LocalLayers > 0)
		{
			const uint32_t resolution = std::min(requirements.LocalResolution, limit);
			const bool sameSize = m_Local.Resolution == resolution;
			if (!sameSize || m_Local.Layers.size() < requirements.LocalLayers)
			{
				if (Result<void> made = CreateMaps(
						m_Local, resolution, requirements.LocalLayers, nvrhi::Format::D32, "Local shadow maps");
				    !made)
				{
					return made.GetError();
				}
			}
		}
		return {};
	}

	Result<nvrhi::IGraphicsPipeline*> ShadowPass::GetPipeline(bool masked, const nvrhi::FramebufferInfo& info)
	{
		for (const Pipeline& pipeline : m_Pipelines)
		{
			if (pipeline.Masked == masked && pipeline.Framebuffer == info)
			{
				return pipeline.Handle.Get();
			}
		}
		ShaderCache& shaders = m_Device.GetShaderCache();
		Result<nvrhi::ShaderHandle> vertex = shaders.Get(masked ? "ShadowDepthMasked.vert" : "ShadowDepth.vert");
		if (!vertex)
		{
			return vertex.GetError();
		}
		nvrhi::GraphicsPipelineDesc desc;
		desc.setPrimType(nvrhi::PrimitiveType::TriangleList)
			.setInputLayout(masked ? m_MaskedInputLayout : m_OpaqueInputLayout)
			.setVertexShader(*vertex)
			.addBindingLayout(m_PushLayout);
		if (masked)
		{
			Result<nvrhi::ShaderHandle> pixel = shaders.Get("ShadowDepthMasked.frag");
			if (!pixel)
			{
				return pixel.GetError();
			}
			desc.setPixelShader(*pixel).addBindingLayout(m_MaterialLayout);
		}
		// No culling: a single-sided surface blocks the light from either side, which leaves no leaks.
		desc.renderState.rasterState.setCullNone().enableDepthClip();
		desc.renderState.depthStencilState.enableDepthTest().enableDepthWrite().disableStencil().setDepthFunc(
			nvrhi::ComparisonFunc::Greater);
		nvrhi::GraphicsPipelineHandle handle = m_Device.GetNvrhiDevice()->createGraphicsPipeline(desc, info);
		if (!handle)
		{
			return Error("NVRHI could not create a shadow pipeline (see the log)");
		}
		m_Pipelines.push_back({ info, masked, handle });
		return handle.Get();
	}

	Result<uint32_t> ShadowPass::Execute(
		nvrhi::ICommandList& commandList, std::span<const ShadowMapDraw> maps, std::span<const DrawCommand> casters)
	{
		uint32_t drawCalls = 0;
		for (const ShadowMapDraw& map : maps)
		{
			const Maps& target = map.Local ? m_Local : m_Cascades;
			if (map.Layer >= target.Layers.size())
			{
				return Error("a shadow map was drawn that was not prepared");
			}
			nvrhi::IFramebuffer* framebuffer = target.Layers[map.Layer];
			commandList.clearDepthStencilTexture(
				target.Texture, nvrhi::TextureSubresourceSet(0, 1, map.Layer, 1), true, 0.0f, false, 0);
			const nvrhi::FramebufferInfoEx& info = framebuffer->getFramebufferInfo();
			for (const uint32_t index : map.Casters)
			{
				const DrawCommand& draw = casters[index];
				const bool masked = draw.Material->Alpha == AlphaMode::Mask;
				Result<nvrhi::IGraphicsPipeline*> pipeline = GetPipeline(masked, info);
				if (!pipeline)
				{
					return pipeline.GetError();
				}
				nvrhi::GraphicsState state =
					nvrhi::GraphicsState()
						.setPipeline(*pipeline)
						.setFramebuffer(framebuffer)
						.setViewport(nvrhi::ViewportState().addViewportAndScissorRect(
							nvrhi::Viewport(static_cast<float>(info.width), static_cast<float>(info.height))))
						.addBindingSet(m_PushBindings)
						.addVertexBuffer(
							nvrhi::VertexBufferBinding().setBuffer(draw.Mesh->Positions).setSlot(0).setOffset(0))
						.setIndexBuffer(nvrhi::IndexBufferBinding()
				                            .setBuffer(draw.Mesh->Indices)
				                            .setFormat(nvrhi::Format::R32_UINT)
				                            .setOffset(0));
				if (masked)
				{
					state.addBindingSet(draw.Material->BindingSet)
						.addVertexBuffer(
							nvrhi::VertexBufferBinding().setBuffer(draw.Mesh->Attributes).setSlot(1).setOffset(0));
				}
				commandList.setGraphicsState(state);
				const glm::mat4 clipFromModel = map.WorldToShadow * draw.Constants.Model;
				commandList.setPushConstants(&clipFromModel, sizeof(clipFromModel));
				const Submesh& submesh = draw.Mesh->Submeshes[draw.SubmeshIndex];
				commandList.drawIndexed(
					nvrhi::DrawArguments().setVertexCount(submesh.IndexCount).setStartIndexLocation(submesh.BaseIndex));
				++drawCalls;
			}
		}
		return drawCalls;
	}
}
