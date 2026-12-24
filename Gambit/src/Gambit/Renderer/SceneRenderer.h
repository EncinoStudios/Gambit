#pragma once

#include "Gambit/Core/Base.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Math/Bounds.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Renderer/DebugDraw.h"
#include "Gambit/Renderer/GpuTypes.h"
#include "Gambit/Renderer/Passes/AmbientOcclusionPass.h"
#include "Gambit/Renderer/Passes/BloomPass.h"
#include "Gambit/Renderer/Passes/MorphPass.h"
#include "Gambit/Renderer/Passes/SceneDrawList.h"
#include "Gambit/Renderer/Passes/ShadowPass.h"
#include "Gambit/Renderer/Passes/SmaaPass.h"
#include "Gambit/Renderer/Passes/TonemapPass.h"
#include "Gambit/Renderer/RenderScene.h"
#include "Gambit/Renderer/RenderView.h"
#include "Gambit/Renderer/Shadows/ShadowMath.h"

#include <nvrhi/nvrhi.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

namespace Gambit
{
	class AssetManager;
	class AutoExposurePass;
	class BackgroundPass;
	class DebugLinePass;
	class DebugViewPass;
	class DepthPrepass;
	class ForwardPass;
	class GraphicsDevice;
	class MeshPipelines;
	class RenderResources;
	class SkyboxPass;

	// What one SceneRenderer::Render call drew.
	struct SceneRenderStats
	{
		uint32_t DrawItems = 0;           // the scene's draw items (a model counts once)
		uint32_t DrawCalls = 0;           // submeshes drawn by the forward pass
		uint32_t CulledDraws = 0;         // submeshes outside the view frustum
		uint64_t Triangles = 0;           // triangles drawn by the forward pass
		uint32_t Lights = 0;              // lights in the light buffer
		uint32_t DebugLines = 0;          // debug lines drawn (the scene's and the engine's shapes)
		uint32_t DeformedMeshes = 0;      // meshes whose morph targets were applied anew
		uint32_t Cascades = 0;            // cascades of the sun's shadow drawn
		uint32_t ShadowDraws = 0;         // draw calls into shadow maps
		uint32_t ShadowedLocalLights = 0; // point and spot lights that got shadow maps
		bool AmbientOcclusion = false;    // ambient occlusion was computed
		bool AntiAliasing = false;        // the picture was anti-aliased
	};

	// The lights of a scene as the shaders read them (Gpu::Light), with physical intensities converted to
	// pre-exposed luminous quantities: lux for directional lights, candela (lumens / 4 pi) for point and spot lights.
	struct PackedLights
	{
		std::vector<Gpu::Light> Lights;
		uint32_t Culled = 0;  // point and spot lights whose range is outside the view
		uint32_t Dropped = 0; // lights beyond SceneRenderer::MaxLights
		// The directional light that casts the sun's shadow (one of the scene's) and its place in Lights: the
		// brightest of those that cast shadows. Null when none does.
		const RenderDirectionalLight* Sun = nullptr;
		uint32_t SunIndex = 0;
		// The point and spot lights in Lights that may cast shadows.
		struct LocalCaster
		{
			uint32_t Index = 0; // into Lights
			bool Spot = false;
			glm::vec3 Position{ 0.0f };
			glm::vec3 Direction{ 0.0f, 0.0f, -1.0f };
			float Range = 0.0f;
			float Presence = 1.0f;   // how far its sphere reaches into the view: 0 at the edge, 1 when it is in view
			float OuterAngle = 0.0f; // radians
			float Strength = 0.0f;   // pre-exposed luminance of the light's intensity
			ShadowFilter Filter = ShadowFilter::PCF;
			float Softness = 0.0f;
			float SourceRadius = 0.0f;
		};
		std::vector<LocalCaster> LocalCasters;
	};

	// Renders views of a RenderScene (D-032): never the World. Each Render call records and submits one command list:
	//
	//     MorphPass     (meshes with morph targets)        -> their deformed vertex streams (D-140)
	//     ShadowPass    (casters of the sun)               -> cascade shadow maps (D-059)
	//     DepthPrepass  (opaque + masked draws)            -> view depth (D32, reversed: 1 near, 0 far)
	//     ForwardPass   (opaque + masked draws)            -> HDR scene color (RGBA16F, pre-exposed luminance);
	//                                                         punctual lights and image-based light
	//     SkyboxPass    (where no surface is)              -> the environment as the background
	//     ForwardPass   (blended draws, back to front)     -> over both
	//     AutoExposure  (ExposureMode Auto: histogram)     -> the view's exposure buffer
	//     Background    (no skybox: the view's ClearColor) -> behind the surfaces in the scene color
	//     BloomPass     (BloomIntensity > 0)               -> the view's bloom chain
	//     TonemapPass   (exposure, bloom, grading, curve)  -> the target's color attachment
	//                   (with anti-aliasing: the view's anti-aliasing color instead)
	//                   or DebugViewPass (RenderDebugView) ->     instead of the picture
	//     SmaaPass      (AntiAliasingMode SMAA, D-134)     -> the smoothed picture into the target
	//     DebugLinePass (scene debug lines, engine shapes) -> the target, depth-tested against the view depth
	//
	// Draw items are interpolated between their previous and current tick with `alpha`, culled against the view
	// frustum and sorted (opaque by pipeline, material and mesh; blended back to front). A draw item's SubmeshIndex
	// and MaterialOverrides apply to Mesh assets; a Model draws every mesh of its nodes with their own materials (the
	// options are ignored for it, with a warning). Each view (RenderView::ViewId) has view targets of its own, sized
	// like its target and kept while it renders, so an editor viewport and a game camera can render in the same
	// frame. GPU copies of assets live in RenderResources. Not thread safe; release it before the device.
	class SceneRenderer
	{
	public:
		static constexpr uint32_t MaxLights = 256;
		// The targets of a view that no Render call used for this many calls are released.
		static constexpr uint64_t TargetIdleRenders = 16;

		SceneRenderer(GraphicsDevice& device, AssetManager& assets);
		~SceneRenderer();
		SceneRenderer(const SceneRenderer&) = delete;
		SceneRenderer& operator=(const SceneRenderer&) = delete;

		// Renders `view` of `scene` at the interpolation factor `alpha` (0 = the previous tick, 1 = the current one)
		// into `target`, a framebuffer with one color attachment (any 8-bit UNORM or sRGB format, or a float format)
		// and no depth attachment; the view is rendered at the target's size. The color attachment is overwritten.
		[[nodiscard]] Result<SceneRenderStats>
		Render(const RenderScene& scene, const RenderView& view, float alpha, nvrhi::IFramebuffer* target);

		[[nodiscard]] RenderResources& GetResources() noexcept { return *m_Resources; }
		[[nodiscard]] GraphicsDevice& GetDevice() const noexcept { return m_Device; }
		// The targets of the view with this id (its HDR scene color and depth as of its latest Render); null when it
		// was not rendered recently.
		[[nodiscard]] const ViewTargets* FindViewTargets(uint64_t viewId) const;
		// Releases every view target (they are recreated on demand).
		void ReleaseViewTargets() noexcept { m_Targets.clear(); }

		// The EV100 the view's latest frame was shown with (before compensation), read back from the GPU, waiting for
		// it: for tools and tests, not for every frame.
		[[nodiscard]] Result<float> ReadExposureEV100(uint64_t viewId);

		// The lights of `scene` at `alpha` for a view with this exposure, the point and spot lights with a range that
		// lies outside `frustum` left out (when one is given), at most MaxLights (directional lights first).
		[[nodiscard]] static PackedLights
		PackLights(const RenderScene& scene, float alpha, float exposure, const Frustum* frustum);
		// Appends the engine debug shapes of the scene's lights (DebugShapes::Lights) and cameras
		// (DebugShapes::Cameras, frusta for targets of `aspectRatio`, drawn up to at most 100 units) at `alpha`.
		static void AppendDebugShapes(
			const RenderScene& scene, DebugShapes shapes, float alpha, float aspectRatio, DebugDrawList& list);

	private:
		// What the post chain of a view reads and writes besides its targets.
		struct ViewPost
		{
			BloomChain Bloom;
			nvrhi::BindingSetHandle TonemapBindings;
			nvrhi::BindingSetHandle ExposureBindings;
			nvrhi::BindingSetHandle BackgroundBindings;
			nvrhi::BindingSetHandle DebugViewBindings;
			// Set 2 of this view and the shadow maps it names (which it keeps alive); made again for other maps.
			nvrhi::BindingSetHandle LightingBindings;
			nvrhi::ITexture* CascadeMaps = nullptr;
			nvrhi::ITexture* LocalMaps = nullptr;
			OcclusionChain Occlusion; // empty until the view first uses ambient occlusion
			SmaaChain Smaa;           // empty while the view does not use anti-aliasing
		};
		struct TargetSlot
		{
			uint64_t ViewId = 0;
			ViewTargets Targets;
			ViewPost Post;
			uint64_t LastUsed = 0;
			// What carries over from frame to frame: the exposure (one float) and what it adapted from.
			nvrhi::BufferHandle Exposure;
			bool Adapting = false;         // the buffer holds an adapted exposure of the histories below
			uint64_t HistoryEpoch = 0;     // the scene's
			uint64_t ViewHistoryEpoch = 0; // the view's
			std::optional<std::chrono::steady_clock::time_point> LastFrame;
		};
		// The post-processing of one frame of a view.
		struct PostFrame
		{
			TonemapSettings Tonemap;
			bool AutoExposure = false;
			bool Restart = false; // adaptation has no history to continue
			float MinEV100 = 0.0f;
			float MaxEV100 = 0.0f;
			float Blend = 1.0f;
			std::chrono::steady_clock::time_point Time;
			RenderDebugView DebugView = RenderDebugView::None;
			bool AntiAlias = false; // smooth the picture
		};

		// The targets of the view, made (again) when it has none of this size.
		[[nodiscard]] Result<TargetSlot*> AcquireTargets(uint64_t viewId, glm::uvec2 size);
		// What the view's post-processing does this frame, with every setting within its range.
		[[nodiscard]] static PostFrame
		PreparePost(const RenderScene& scene, const RenderView& view, const TargetSlot& slot);
		// Fills m_Draws (and m_Bounds with the world bounds of the drawn submeshes when `collectBounds`) and m_Casters
		// with what casts shadows, in view or not.
		void BuildDrawList(
			const RenderScene& scene, const RenderView& view, float alpha, const Frustum& frustum, bool collectBounds,
			SceneRenderStats& stats);
		// One posed skinned mesh of the frame: its joint matrices in m_Palette and the box they can put it in.
		struct PosedMesh
		{
			uint32_t JointOffset = 0;
			AABB Bounds;           // in the animator's space
			bool Mirrored = false; // the joints turn the triangles inside out
		};
		void AddMesh(
			AssetHandle meshHandle, const glm::mat4& world, int32_t submeshIndex,
			std::span<const AssetHandle> materialOverrides, bool castShadows, bool receiveShadows,
			const RenderView& view, const Frustum& frustum, bool collectBounds, SceneRenderStats& stats,
			const PosedMesh* posed = nullptr, int32_t morph = -1);
		// A mesh with morph targets or a vertex cache that the view or its shadows may draw deformed (D-140, D-141).
		struct MorphRequest
		{
			MorphInstance Instance;
			const GpuMesh* Mesh = nullptr;
			std::vector<float> Weights; // empty for a cache
			Ref<VertexCache> Cache;
			VertexCacheSample Sample;
			// Around the cache at Sample, in mesh space.
			AABB CacheBounds;
			bool Visible = false; // one of its draws is in view
		};
		// The request for a mesh with these weights (one per target); -1 for a mesh without targets or with all of
		// them at 0, which is drawn as it is.
		[[nodiscard]] int32_t
		RequestMorph(const MorphInstance& instance, const GpuMesh& mesh, std::vector<float> weights);
		// The request for the cache an item plays on its mesh, at `alpha` between the ticks; -1 when it cannot be
		// played, and the mesh is drawn as it is (reported once; the simulation reports it too).
		[[nodiscard]] int32_t RequestCache(const RenderDrawItem& item, const GpuMesh& mesh, float alpha);
		// Appends the joint matrices of a skinned mesh in the pose at `alpha` (without a pose of its skeleton: its
		// rest pose) to m_Palette. Nullopt when its skeleton does not load: the mesh is then drawn as it is bound.
		[[nodiscard]] std::optional<PosedMesh> PoseMesh(const RenderPose* pose, const GpuMesh& mesh, float alpha);
		// Puts m_Palette into the joint buffer, which grows as needed, and binds it for the passes.
		[[nodiscard]] Result<void> PrepareJointPalette();
		// The shadow maps of the view: what is in them, and the constants and slices the shaders sample them with.
		struct ShadowFrame
		{
			ShadowMapRequirements Requirements;
			std::vector<ShadowCascade> Cascades;
			Gpu::ShadowConstants Constants;
			std::vector<Gpu::ShadowSlice> Slices;
			std::vector<ShadowMapDraw> Maps;
			std::vector<LocalShadow> Locals;
			struct LightShadow
			{
				uint32_t Light = 0; // into PackedLights::Lights
				glm::vec4 Shadow{ 0.0f };
				float Strength = 1.0f;
			};
			std::vector<LightShadow> LightShadows;
		};
		[[nodiscard]] ShadowFrame PlanShadows(
			const RenderScene& scene, const RenderView& view, float alpha, const PackedLights& lights,
			RenderDebugView debugView) const;
		void PlanLocalShadows(
			ShadowFrame& frame, const ShadowSettings& settings, const RenderView& view,
			const PackedLights& lights) const;
		// Gives the draws of every request that is in view or in a shadow map deformed streams.
		[[nodiscard]] Result<void> PrepareMorphs(const ShadowFrame& shadows);
		// Makes the view's occlusion targets when this frame computes occlusion; false when it does not.
		[[nodiscard]] Result<bool> PrepareOcclusion(TargetSlot& slot, const AmbientOcclusionSettings& settings);
		[[nodiscard]] Result<void> BindLighting(TargetSlot& slot);
		// Makes the view's anti-aliasing targets for a target of this format when the frame needs them, and releases
		// them when it does not.
		[[nodiscard]] Result<void> PrepareSmaa(TargetSlot& slot, const PostFrame& post, nvrhi::Format targetFormat);
		[[nodiscard]] Result<uint64_t> Record(
			const RenderView& view, const TargetSlot& slot, const PostFrame& post, nvrhi::IFramebuffer* target,
			const Gpu::FrameConstants& constants, std::span<const Gpu::Light> lights, const ShadowFrame& shadows,
			const AmbientOcclusionSettings& occlusion, bool skybox, uint32_t& shadowDraws);
		// Fills the environment's constants and binds its cubemap; true when the skybox is to be drawn.
		[[nodiscard]] Result<bool> PrepareEnvironment(
			const RenderScene& scene, const RenderView& view, float exposure, Gpu::FrameConstants& constants);
		// The frame binding set with `cube` as the environment's cubemap (kept while the cube stays the same).
		[[nodiscard]] Result<void> BindEnvironment(nvrhi::ITexture* cube);

		GraphicsDevice& m_Device;
		AssetManager& m_Assets;
		Scope<RenderResources> m_Resources;
		nvrhi::CommandListHandle m_CommandList;
		nvrhi::BindingLayoutHandle m_FrameLayout;
		nvrhi::BindingLayoutHandle m_LightingLayout;
		nvrhi::BufferHandle m_ShadowConstants;
		nvrhi::BufferHandle m_ShadowSlices;
		nvrhi::SamplerHandle m_ShadowSampler;
		nvrhi::BufferHandle m_FrameConstants;
		nvrhi::BufferHandle m_LightBuffer;
		nvrhi::BufferHandle m_JointBuffer; // the joint matrices of the frame's skinned draws
		nvrhi::BindingSetHandle m_FrameBindingSet;
		nvrhi::ITexture* m_BoundCube = nullptr; // the cubemap of m_FrameBindingSet, which keeps it alive
		nvrhi::TextureHandle m_BrdfLut;
		nvrhi::TextureHandle m_BlackCube; // bound when there is no environment
		nvrhi::SamplerHandle m_EnvironmentSampler;
		Scope<MeshPipelines> m_Pipelines;
		Scope<ShadowPass> m_ShadowPass;
		Scope<MorphPass> m_MorphPass;
		Scope<DepthPrepass> m_DepthPrepass;
		Scope<AmbientOcclusionPass> m_OcclusionPass;
		nvrhi::TextureHandle m_NoOcclusion; // bound where a view has none (never sampled)
		Scope<ForwardPass> m_ForwardPass;
		Scope<SkyboxPass> m_SkyboxPass;
		Scope<AutoExposurePass> m_AutoExposurePass;
		Scope<BackgroundPass> m_BackgroundPass;
		Scope<BloomPass> m_BloomPass;
		Scope<TonemapPass> m_TonemapPass;
		Scope<DebugLinePass> m_DebugLinePass;
		Scope<DebugViewPass> m_DebugViewPass;
		Scope<SmaaPass> m_SmaaPass; // made when a view first needs it

		std::vector<TargetSlot> m_Targets;
		uint64_t m_RenderCount = 0;
		SceneDrawList m_Draws;
		std::vector<AABB> m_Bounds;
		std::vector<DrawCommand> m_Casters; // opaque and masked, sorted like the view's
		std::vector<AABB> m_CasterBounds;   // of m_Casters
		std::vector<glm::mat4> m_Palette;   // of m_Draws and m_Casters
		std::vector<MorphRequest> m_Morphs; // of m_Draws and m_Casters
		DebugDrawList m_ShapeLines;
		std::vector<DebugLine> m_Lines;
		uint32_t m_NextOrder = 0;
		std::unordered_set<AssetHandle> m_ReportedCaches;       // vertex caches that cannot be played; lookups only
		std::unordered_set<AssetHandle> m_ReportedSubmeshes;    // meshes asked for a submesh they lack; lookups only
		std::unordered_set<AssetHandle> m_ReportedModelOptions; // models drawn with mesh-only options; lookups only
		bool m_ReportedLightOverflow = false;
	};
}
