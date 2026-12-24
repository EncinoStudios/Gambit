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

		const char* GetVertexShaderName(bool masked, bool skinned)
		{
			if (masked)
			{
				return skinned ? "ShadowDepthMaskedSkinned.vert" : "ShadowDepthMasked.vert";
			}
			return skinned ? "ShadowDepthSkinned.vert" : "ShadowDepth.vert";
		}
	}

	ShadowPass::ShadowPass(GraphicsDevice& device, nvrhi::IBindingLayout* materialLayout)
		: m_Device(device), m_MaterialLayout(materialLayout)
	{
		Result<nvrhi::BindingLayoutHandle> layout = CreateBindingLayout(
			device,
			MakeBindingLayoutDesc(
				nvrhi::ShaderType::Vertex, 0,
				{ nvrhi::BindingLayoutItem::PushConstants(
					  Gpu::ShadowDrawConstantsSlot, sizeof(Gpu::ShadowDrawConstants)),
		          nvrhi::BindingLayoutItem::StructuredBuffer_SRV(Gpu::ShadowJointPaletteSlot) }));
		GB_CORE_VERIFY(layout.HasValue(), "{}", layout.GetError().Message);
		m_PushLayout = *layout;

		constexpr uint32_t Stride = sizeof(Gpu::VertexAttributes);
		constexpr uint32_t SkinStride = sizeof(Gpu::SkinVertex);
		const auto createInputLayout = [&](bool masked, bool skinned, const char* shaderName) {
			std::vector attributes = { Attribute("POSITION", nvrhi::Format::RGB32_FLOAT, 0, 0, sizeof(glm::vec3)) };
			if (masked)
			{
				attributes.push_back(
					Attribute("TEXCOORD0", nvrhi::Format::RG32_FLOAT, 1, offsetof(Gpu::VertexAttributes, UV0), Stride));
				attributes.push_back(
					Attribute("COLOR", nvrhi::Format::RGBA32_FLOAT, 1, offsetof(Gpu::VertexAttributes, Color), Stride));
			}
			if (skinned)
			{
				// The stream after the last one in use.
				const uint32_t stream = masked ? 2 : 1;
				attributes.push_back(Attribute(
					"JOINTS", nvrhi::Format::RGBA16_UINT, stream, offsetof(Gpu::SkinVertex, Joints), SkinStride));
				attributes.push_back(Attribute(
					"WEIGHTS", nvrhi::Format::RGBA32_FLOAT, stream, offsetof(Gpu::SkinVertex, Weights), SkinStride));
			}
			Result<nvrhi::ShaderHandle> shader = device.GetShaderCache().Get(shaderName);
			GB_CORE_VERIFY(shader.HasValue(), "{}", shader.GetError().Message);
			nvrhi::InputLayoutHandle inputLayout = device.GetNvrhiDevice()->createInputLayout(
				attributes.data(), static_cast<uint32_t>(attributes.size()), *shader);
			GB_CORE_VERIFY(inputLayout != nullptr, "NVRHI could not create the input layout of {}", shaderName);
			return inputLayout;
		};
		for (const bool masked : { false, true })
		{
			for (const bool skinned : { false, true })
			{
				m_InputLayouts[masked][skinned] =
					createInputLayout(masked, skinned, GetVertexShaderName(masked, skinned));
			}
		}

		// Something to bind where no shadow is drawn (the shaders do not sample it then).
		Result<Ref<Maps>> none = CreateMaps(false, 1, 1, nvrhi::Format::D32);
		GB_CORE_VERIFY(none.HasValue(), "{}", none.GetError().Message);
		m_NoMaps = *none;
		m_Cascades = m_NoMaps;
		m_Local = m_NoMaps;
	}

	Result<Ref<ShadowPass::Maps>>
	ShadowPass::CreateMaps(bool local, uint32_t resolution, uint32_t layers, nvrhi::Format format) const
	{
		const char* name = local ? "Local shadow maps" : "Cascade shadow maps";
		nvrhi::IDevice& device = *m_Device.GetNvrhiDevice();
		Ref<Maps> maps = CreateRef<Maps>();
		maps->Local = local;
		maps->Resolution = resolution;
		maps->Format = format;
		maps->Texture = device.createTexture(nvrhi::TextureDesc()
		                                         .setDimension(nvrhi::TextureDimension::Texture2DArray)
		                                         .setWidth(resolution)
		                                         .setHeight(resolution)
		                                         .setArraySize(layers)
		                                         .setFormat(format)
		                                         .setIsRenderTarget(true)
		                                         .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                         .setKeepInitialState(true)
		                                         .setDebugName(name));
		if (!maps->Texture)
		{
			return Error::Format(
				"NVRHI could not create {} of {} x {}x{} texels (see the log)", name, layers, resolution, resolution);
		}
		for (uint32_t layer = 0; layer < layers; ++layer)
		{
			maps->Layers.push_back(device.createFramebuffer(nvrhi::FramebufferDesc().setDepthAttachment(
				nvrhi::FramebufferAttachment().setTexture(maps->Texture).setArraySlice(layer))));
			if (!maps->Layers.back())
			{
				return Error::Format("NVRHI could not create a framebuffer of {} (see the log)", name);
			}
		}
		return maps;
	}

	Result<Ref<ShadowPass::Maps>>
	ShadowPass::AcquireMaps(bool local, uint32_t resolution, uint32_t layers, nvrhi::Format format)
	{
		resolution = std::min(resolution, m_Device.GetInfo().Limits.MaxTextureDimension2D);
		const auto found = std::ranges::find_if(m_Maps, [&](const Ref<Maps>& maps) {
			return maps->Local == local && maps->Resolution == resolution && maps->Format == format;
		});
		if (found != m_Maps.end())
		{
			if ((*found)->Layers.size() >= layers)
			{
				(*found)->LastUse = m_PrepareCount;
				return *found;
			}
			m_Maps.erase(found);
		}
		Result<Ref<Maps>> created = CreateMaps(local, resolution, layers, format);
		if (created)
		{
			(*created)->LastUse = m_PrepareCount;
			m_Maps.push_back(*created);
		}
		return created;
	}

	Result<void> ShadowPass::Prepare(const ShadowMapRequirements& requirements)
	{
		++m_PrepareCount;
		m_Cascades = m_NoMaps;
		m_Local = m_NoMaps;
		if (requirements.Cascades > 0)
		{
			Result<Ref<Maps>> maps =
				AcquireMaps(false, requirements.CascadeResolution, requirements.Cascades, requirements.CascadeFormat);
			if (!maps)
			{
				return maps.GetError();
			}
			m_Cascades = *maps;
		}
		if (requirements.LocalLayers > 0)
		{
			Result<Ref<Maps>> maps =
				AcquireMaps(true, requirements.LocalResolution, requirements.LocalLayers, nvrhi::Format::D32);
			if (!maps)
			{
				return maps.GetError();
			}
			m_Local = *maps;
		}
		std::erase_if(m_Maps, [&](const Ref<Maps>& maps) { return m_PrepareCount - maps->LastUse > KeepUnused; });
		return {};
	}

	Result<nvrhi::IGraphicsPipeline*>
	ShadowPass::GetPipeline(bool masked, bool skinned, const nvrhi::FramebufferInfo& info)
	{
		for (const Pipeline& pipeline : m_Pipelines)
		{
			if (pipeline.Masked == masked && pipeline.Skinned == skinned && pipeline.Framebuffer == info)
			{
				return pipeline.Handle.Get();
			}
		}
		ShaderCache& shaders = m_Device.GetShaderCache();
		Result<nvrhi::ShaderHandle> vertex = shaders.Get(GetVertexShaderName(masked, skinned));
		if (!vertex)
		{
			return vertex.GetError();
		}
		nvrhi::GraphicsPipelineDesc desc;
		desc.setPrimType(nvrhi::PrimitiveType::TriangleList)
			.setInputLayout(m_InputLayouts[masked][skinned])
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
		m_Pipelines.push_back({ info, masked, skinned, handle });
		return handle.Get();
	}

	Result<void> ShadowPass::SetJointPalette(nvrhi::IBuffer* palette)
	{
		if (palette == m_Palette)
		{
			return {};
		}
		Result<nvrhi::BindingSetHandle> bindings = CreateBindingSet(
			m_Device, m_PushLayout,
			{ nvrhi::BindingSetItem::PushConstants(Gpu::ShadowDrawConstantsSlot, sizeof(Gpu::ShadowDrawConstants)),
		      nvrhi::BindingSetItem::StructuredBuffer_SRV(Gpu::ShadowJointPaletteSlot, palette) });
		if (!bindings)
		{
			return bindings.GetError();
		}
		m_PushBindings = *bindings;
		m_Palette = palette;
		return {};
	}

	Result<uint32_t> ShadowPass::Execute(
		nvrhi::ICommandList& commandList, std::span<const ShadowMapDraw> maps, std::span<const DrawCommand> casters)
	{
		uint32_t drawCalls = 0;
		for (const ShadowMapDraw& map : maps)
		{
			const Maps& target = map.Local ? *m_Local : *m_Cascades;
			if (&target == m_NoMaps.get() || map.Layer >= target.Layers.size())
			{
				return Error("a shadow map was drawn that was not prepared");
			}
			nvrhi::IFramebuffer* framebuffer = target.Layers[map.Layer];
			commandList.clearDepthStencilTexture(
				target.Texture, nvrhi::TextureSubresourceSet(0, 1, map.Layer, 1), true, 0.0f, false, 0);
			const nvrhi::FramebufferInfoEx& info = framebuffer->getFramebufferInfo();
			// The state only changes with the mesh and, for masked casters, the material.
			std::optional<std::tuple<const GpuMesh*, nvrhi::IBuffer*, const GpuMaterial*, bool>> current;
			for (const uint32_t index : map.Casters)
			{
				const DrawCommand& draw = casters[index];
				const bool masked = draw.Material->Alpha == AlphaMode::Mask;
				const auto key =
					std::make_tuple(draw.Mesh, draw.Positions, masked ? draw.Material : nullptr, draw.Skinned);
				if (current != key)
				{
					Result<nvrhi::IGraphicsPipeline*> pipeline = GetPipeline(masked, draw.Skinned, info);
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
								nvrhi::VertexBufferBinding().setBuffer(draw.Positions).setSlot(0).setOffset(0))
							.setIndexBuffer(nvrhi::IndexBufferBinding()
					                            .setBuffer(draw.Mesh->Indices)
					                            .setFormat(nvrhi::Format::R32_UINT)
					                            .setOffset(0));
					if (masked)
					{
						state.addBindingSet(draw.Material->BindingSet)
							.addVertexBuffer(
								nvrhi::VertexBufferBinding().setBuffer(draw.Attributes).setSlot(1).setOffset(0));
					}
					if (draw.Skinned)
					{
						state.addVertexBuffer(nvrhi::VertexBufferBinding()
						                          .setBuffer(draw.Mesh->SkinVertices)
						                          .setSlot(masked ? 2 : 1)
						                          .setOffset(0));
					}
					commandList.setGraphicsState(state);
					current = key;
				}
				const Gpu::ShadowDrawConstants constants{ map.WorldToShadow * draw.Constants.Model,
					                                      draw.Constants.JointOffset };
				commandList.setPushConstants(&constants, sizeof(constants));
				const Submesh& submesh = draw.Mesh->Submeshes[draw.SubmeshIndex];
				commandList.drawIndexed(
					nvrhi::DrawArguments().setVertexCount(submesh.IndexCount).setStartIndexLocation(submesh.BaseIndex));
				++drawCalls;
			}
		}
		return drawCalls;
	}
}
