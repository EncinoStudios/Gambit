#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Renderer/Passes/SceneDrawList.h"

#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <span>
#include <vector>

namespace Gambit
{
	class GraphicsDevice;

	// One map to draw: a layer of the cascade maps (the sun) or of the local maps (point and spot lights), how to
	// project into it, and what casts into it (indices into the caster list).
	struct ShadowMapDraw
	{
		bool Local = false;
		uint32_t Layer = 0;
		glm::mat4 WorldToShadow{ 1.0f }; // reversed depth: 1 nearest to the light
		std::span<const uint32_t> Casters;
	};

	// The sizes of the shadow maps a frame needs.
	struct ShadowMapRequirements
	{
		uint32_t Cascades = 0;
		uint32_t CascadeResolution = 0;
		nvrhi::Format CascadeFormat = nvrhi::Format::D32;
		uint32_t LocalLayers = 0;
		uint32_t LocalResolution = 0;
	};

	// Draws the depth of the shadow casters into the shadow maps (D-059). Owns the maps: depth texture arrays, one
	// for the sun's cascades and one for the maps of point and spot lights, shared by every view (each view draws its
	// own before it reads them). Inputs: the caster draws. Output: the maps the given draws name, cleared to 0.
	class ShadowPass
	{
	public:
		// `materialLayout` is set 1 of the alpha-masked casters (RenderResources).
		ShadowPass(GraphicsDevice& device, nvrhi::IBindingLayout* materialLayout);

		// Makes the maps of these sizes (again when they differ from what there is; local layers only grow). Maps
		// that are not needed stay as they are; before the first need they are a single empty texel.
		[[nodiscard]] Result<void> Prepare(const ShadowMapRequirements& requirements);
		// Returns the number of draw calls.
		[[nodiscard]] Result<uint32_t> Execute(
			nvrhi::ICommandList& commandList, std::span<const ShadowMapDraw> maps,
			std::span<const DrawCommand> casters);

		[[nodiscard]] nvrhi::ITexture* GetCascadeMaps() const noexcept { return m_Cascades.Texture; }
		[[nodiscard]] nvrhi::ITexture* GetLocalMaps() const noexcept { return m_Local.Texture; }
		// Changes whenever a map texture was replaced (binding sets that name them are then out of date).
		[[nodiscard]] uint64_t GetGeneration() const noexcept { return m_Generation; }

	private:
		struct Maps
		{
			nvrhi::TextureHandle Texture;
			std::vector<nvrhi::FramebufferHandle> Layers;
			uint32_t Resolution = 0;
			nvrhi::Format Format = nvrhi::Format::UNKNOWN;
		};
		struct Pipeline
		{
			nvrhi::FramebufferInfo Framebuffer;
			bool Masked = false;
			nvrhi::GraphicsPipelineHandle Handle;
		};

		[[nodiscard]] Result<void>
		CreateMaps(Maps& maps, uint32_t resolution, uint32_t layers, nvrhi::Format format, const char* name);
		[[nodiscard]] Result<nvrhi::IGraphicsPipeline*> GetPipeline(bool masked, const nvrhi::FramebufferInfo& info);

		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_PushLayout;
		nvrhi::BindingLayoutHandle m_MaterialLayout;
		nvrhi::BindingSetHandle m_PushBindings;
		nvrhi::InputLayoutHandle m_OpaqueInputLayout;
		nvrhi::InputLayoutHandle m_MaskedInputLayout;
		std::vector<Pipeline> m_Pipelines;
		Maps m_Cascades;
		Maps m_Local;
		uint64_t m_Generation = 0;
	};
}
