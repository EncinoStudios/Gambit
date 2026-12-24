#pragma once

#include "Gambit/Math/Bounds.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Renderer/GpuTypes.h"
#include "Gambit/Renderer/RenderResources.h"

#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <vector>

namespace Gambit
{
	// One submesh to draw with one material and transform: what the scene passes consume.
	struct DrawCommand
	{
		const GpuMesh* Mesh = nullptr;
		uint32_t SubmeshIndex = 0;
		// The first two vertex streams: the mesh's own, or deformed ones (MorphPass).
		nvrhi::IBuffer* Positions = nullptr;
		nvrhi::IBuffer* Attributes = nullptr;
		int32_t Morph = -1; // the SceneRenderer's deformation request that these streams come from
		const GpuMaterial* Material = nullptr;
		AssetHandle MeshHandle; // sort keys: the assets behind Mesh and Material
		AssetHandle MaterialHandle;
		Gpu::DrawConstants Constants;
		AABB Bounds;           // in world space
		bool Mirrored = false; // the transform flips the winding (negative determinant)
		bool Skinned = false;  // posed by the joint matrices from Constants.JointOffset
		float Distance = 0.0f; // from the eye to the center of the world bounds
		uint32_t Order = 0;    // position in the scene, the last tie breaker of sorting
	};

	// The draws of one view, sorted by the SceneRenderer: opaque and alpha-masked ones grouped by pipeline, material
	// and mesh (fewest state changes), blended ones back to front.
	struct SceneDrawList
	{
		std::vector<DrawCommand> Opaque;
		std::vector<DrawCommand> Transparent;

		void Clear()
		{
			Opaque.clear();
			Transparent.clear();
		}
	};

	// The render targets of a view of one size: HDR scene color and reversed depth (0 is the far plane).
	struct ViewTargets
	{
		static constexpr nvrhi::Format SceneColorFormat = nvrhi::Format::RGBA16_FLOAT;
		static constexpr nvrhi::Format DepthFormat = nvrhi::Format::D32;
		// View-space normals of the opaque and masked surfaces, octahedrally encoded (Include/Normals.glsl).
		static constexpr nvrhi::Format NormalFormat = nvrhi::Format::RG16_FLOAT;

		glm::uvec2 Size{ 0 };
		// What ambient occlusion the view's last render computed (r: visibility); null when it computed none.
		nvrhi::TextureHandle AmbientOcclusion;
		nvrhi::TextureHandle SceneColor;
		nvrhi::TextureHandle Depth;
		nvrhi::TextureHandle Normals;
		nvrhi::FramebufferHandle DepthFramebuffer;      // normals and depth (the prepass)
		nvrhi::FramebufferHandle SceneFramebuffer;      // scene color and depth
		nvrhi::FramebufferHandle SceneColorFramebuffer; // scene color only (the background behind the surfaces)
	};

	// What every scene pass of a view reads: the command list being recorded, the view's targets and draws, and the
	// binding set of descriptor set 0 (frame constants, lights, draw push constants).
	struct SceneFrame
	{
		nvrhi::ICommandList& CommandList;
		const ViewTargets& Targets;
		const SceneDrawList& Draws;
		nvrhi::IBindingSet* FrameBindingSet = nullptr;
		nvrhi::IBindingSet* LightingBindingSet = nullptr; // set 2 of the forward pass: the view's shadows
	};
}
