#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Math/Math.h"

#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <utility>
#include <vector>

namespace Gambit
{
	class GraphicsDevice;

	// The textures of one view's anti-aliasing, made for its size and its target's format.
	struct SmaaChain
	{
		glm::uvec2 Size{ 0 };
		nvrhi::Format TargetFormat = nvrhi::Format::UNKNOWN;
		// What tonemapping writes instead of the target. For an 8-bit target it holds what the target would, read
		// through an sRGB view for blending and a UNORM view for the edges; for others it holds linear values.
		nvrhi::TextureHandle Color;
		nvrhi::FramebufferHandle ColorFramebuffer;
		nvrhi::TextureHandle Edges;
		nvrhi::FramebufferHandle EdgesFramebuffer;
		nvrhi::TextureHandle Weights;
		nvrhi::FramebufferHandle WeightsFramebuffer;
		nvrhi::BindingSetHandle EdgeBindings;
		nvrhi::BindingSetHandle WeightBindings;
		nvrhi::BindingSetHandle BlendBindings;
		nvrhi::BindingSetHandle ViewBindings;
		uint32_t EdgeFlags = 0; // the SmaaConstants::Flags of the shaders
		uint32_t BlendFlags = 0;
	};

	// SMAA 1x (D-121, D-134) with the reference's shader and lookup textures (ThirdParty/smaa), preset High: edge
	// detection on encoded values, blending weights, neighborhood blending in linear light. Input: the picture in the
	// chain's color texture. Output: a framebuffer of the chain's size and target format with one color attachment.
	// Pixels that no edge touches come out bit for bit as they went in.
	class SmaaPass
	{
	public:
		explicit SmaaPass(GraphicsDevice& device);

		[[nodiscard]] Result<SmaaChain> CreateChain(glm::uvec2 size, nvrhi::Format targetFormat);
		// The edges of the chain's color into its edges texture.
		[[nodiscard]] Result<void> DetectEdges(nvrhi::ICommandList& commandList, const SmaaChain& chain);
		// After DetectEdges: the smoothed picture into `output`.
		[[nodiscard]] Result<void>
		Resolve(nvrhi::ICommandList& commandList, const SmaaChain& chain, nvrhi::IFramebuffer* output);
		// After DetectEdges: the edges instead of the picture, red at the left of a pixel and green at its top.
		[[nodiscard]] Result<void>
		ShowEdges(nvrhi::ICommandList& commandList, const SmaaChain& chain, nvrhi::IFramebuffer* output);

	private:
		// One pipeline per kind of framebuffer.
		using Pipelines = std::vector<std::pair<nvrhi::FramebufferInfo, nvrhi::GraphicsPipelineHandle>>;

		[[nodiscard]] Result<void> Draw(
			nvrhi::ICommandList& commandList, Pipelines& pipelines, const char* shader, nvrhi::IBindingLayout* layout,
			nvrhi::IFramebuffer* output, nvrhi::IBindingSet* bindings, const SmaaChain& chain, uint32_t flags);

		GraphicsDevice& m_Device;
		nvrhi::BindingLayoutHandle m_EdgeLayout;
		nvrhi::BindingLayoutHandle m_WeightLayout;
		nvrhi::BindingLayoutHandle m_BlendLayout;
		nvrhi::BindingLayoutHandle m_ViewLayout;
		nvrhi::SamplerHandle m_LinearSampler;
		nvrhi::SamplerHandle m_PointSampler;
		nvrhi::TextureHandle m_Area;
		nvrhi::TextureHandle m_Search;
		Pipelines m_EdgePipelines;
		Pipelines m_WeightPipelines;
		Pipelines m_BlendPipelines;
		Pipelines m_ViewPipelines;
	};
}
