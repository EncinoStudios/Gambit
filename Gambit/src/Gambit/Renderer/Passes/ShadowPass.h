#pragma once

#include "Gambit/Core/Base.h"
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
	// own before it reads them). Scenes with other settings get maps of their own, so views that take turns do not
	// make maps each time, and what no view has needed for a while is released. Inputs: the caster draws. Output: the
	// maps the given draws name, cleared to 0.
	class ShadowPass
	{
	public:
		// `materialLayout` is set 1 of the alpha-masked casters (RenderResources).
		ShadowPass(GraphicsDevice& device, nvrhi::IBindingLayout* materialLayout);

		// How many calls of Prepare maps are kept for after their last use.
		static constexpr uint64_t KeepUnused = 120;

		// Chooses the maps for the next Execute, once per view and frame: those of these sizes, which are made when
		// there are none yet (with too few layers: made again), or a single empty texel for maps that are not needed.
		[[nodiscard]] Result<void> Prepare(const ShadowMapRequirements& requirements);
		// The joint matrices that skinned casters read; call before the first Execute and when the buffer changes.
		[[nodiscard]] Result<void> SetJointPalette(nvrhi::IBuffer* palette);
		// Returns the number of draw calls.
		[[nodiscard]] Result<uint32_t> Execute(
			nvrhi::ICommandList& commandList, std::span<const ShadowMapDraw> maps,
			std::span<const DrawCommand> casters);

		// The maps chosen by the last Prepare.
		[[nodiscard]] nvrhi::ITexture* GetCascadeMaps() const noexcept { return m_Cascades->Texture; }
		[[nodiscard]] nvrhi::ITexture* GetLocalMaps() const noexcept { return m_Local->Texture; }
		// How many sets of maps there are on the GPU.
		[[nodiscard]] size_t GetMapCount() const noexcept { return m_Maps.size(); }

	private:
		struct Maps
		{
			bool Local = false;
			uint32_t Resolution = 0;
			nvrhi::Format Format = nvrhi::Format::UNKNOWN;
			nvrhi::TextureHandle Texture;
			std::vector<nvrhi::FramebufferHandle> Layers;
			uint64_t LastUse = 0; // the count of Prepare calls then
		};
		struct Pipeline
		{
			nvrhi::FramebufferInfo Framebuffer;
			bool Masked = false;
			bool Skinned = false;
			nvrhi::GraphicsPipelineHandle Handle;
		};

		[[nodiscard]] Result<Ref<Maps>>
		CreateMaps(bool local, uint32_t resolution, uint32_t layers, nvrhi::Format format) const;
		[[nodiscard]] Result<Ref<Maps>>
		AcquireMaps(bool local, uint32_t resolution, uint32_t layers, nvrhi::Format format);
		[[nodiscard]] Result<nvrhi::IGraphicsPipeline*>
		GetPipeline(bool masked, bool skinned, const nvrhi::FramebufferInfo& info);

		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_PushLayout;
		nvrhi::BindingLayoutHandle m_MaterialLayout;
		nvrhi::BindingSetHandle m_PushBindings;
		nvrhi::IBuffer* m_Palette = nullptr;           // of m_PushBindings, which keeps it alive
		nvrhi::InputLayoutHandle m_InputLayouts[2][2]; // by masked and skinned
		std::vector<Pipeline> m_Pipelines;
		std::vector<Ref<Maps>> m_Maps;
		Ref<Maps> m_NoMaps; // a single empty texel
		Ref<Maps> m_Cascades;
		Ref<Maps> m_Local;
		uint64_t m_PrepareCount = 0;
	};
}
