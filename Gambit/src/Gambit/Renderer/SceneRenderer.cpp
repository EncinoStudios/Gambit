#include "gbpch.h"

#include "Gambit/Renderer/SceneRenderer.h"

#include "Gambit/Animation/Skeleton.h"
#include "Gambit/Asset/AssetManager.h"
#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/PipelineUtils.h"
#include "Gambit/Renderer/EnvironmentMap.h"
#include "Gambit/Renderer/Internal/Bounded.h"
#include "Gambit/Renderer/MeshUtils.h"
#include "Gambit/Renderer/Passes/AutoExposurePass.h"
#include "Gambit/Renderer/Passes/BackgroundPass.h"
#include "Gambit/Renderer/Passes/DebugLinePass.h"
#include "Gambit/Renderer/Passes/DebugViewPass.h"
#include "Gambit/Renderer/Passes/DepthPrepass.h"
#include "Gambit/Renderer/Passes/ForwardPass.h"
#include "Gambit/Renderer/Passes/MeshPipelines.h"
#include "Gambit/Renderer/Passes/SkyboxPass.h"
#include "Gambit/Renderer/RenderResources.h"

namespace Gambit
{
	namespace
	{
		// The farthest a debug camera frustum is drawn (a far plane of 1000 would hide everything else).
		constexpr float MaxDebugFrustumDepth = 100.0f;
		// Above this angle a spot light's cone is a hemisphere: tan() and the cone shape degenerate.
		constexpr float MaxSpotAngle = 89.0f;
		// Auto exposure measures what it has not yet decided, so the scene is pre-exposed for dim-to-bright content
		// that half floats hold well.
		constexpr float AutoPreExposureEV100 = 10.0f;
		// A frame that took longer (a stall, a hidden window) adapts no further than this.
		constexpr float MaxAdaptationStep = 1.0f;
		// cd/m^2 of an environment value of 1: far beyond the surface of the sun, and finite when exposed.
		constexpr float MaxLuminance = 1e12f;
		// Joint matrices the joint buffer holds at least; it doubles when a frame needs more.
		constexpr size_t MinPaletteCapacity = 256;

		float BoundedEV100(float value, float fallback)
		{
			return Bounded(value, MinExposureEV100, MaxExposureEV100, fallback);
		}

		bool IsFinite(const glm::vec4& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) && std::isfinite(value.w);
		}

		glm::vec3 GetPosition(const glm::mat4& transform)
		{
			return glm::vec3(transform[3]);
		}

		// The entity's -Z axis (lights shine and cameras look along it), normalized; -Z for degenerate transforms.
		glm::vec3 GetForward(const glm::mat4& transform)
		{
			const glm::vec3 axis(transform[2]);
			const float length = glm::length(axis);
			return length > 0.0f && std::isfinite(length) ? -axis / length : glm::vec3(0.0f, 0.0f, -1.0f);
		}

		// The largest channel scaled to 1 (debug shapes show the hue of a light, not its intensity).
		glm::vec4 DebugColorOf(const glm::vec3& color)
		{
			const float largest = std::max({ color.r, color.g, color.b });
			return largest > 0.0f ? glm::vec4(color / largest, 1.0f) : glm::vec4(1.0f);
		}

		AmbientOcclusionSettings BoundedOcclusionSettings(const AmbientOcclusionSettings& settings)
		{
			const AmbientOcclusionSettings defaults;
			AmbientOcclusionSettings bounded = settings;
			bounded.Radius = Bounded(settings.Radius, 0.01f, 10.0f, defaults.Radius);
			bounded.Intensity = Bounded(settings.Intensity, 0.0f, 4.0f, defaults.Intensity);
			bounded.Falloff = Bounded(settings.Falloff, 0.0f, 1.0f, defaults.Falloff);
			bounded.Slices = std::clamp(settings.Slices, 1u, 8u);
			bounded.Steps = std::clamp(settings.Steps, 1u, 16u);
			bounded.BlurRadius = std::min(settings.BlurRadius, 8u);
			bounded.BlurTolerance = Bounded(settings.BlurTolerance, 0.001f, 1.0f, defaults.BlurTolerance);
			return bounded;
		}

		Gpu::DrawConstants
		MakeDrawConstants(const glm::mat4& world, const glm::mat3& normalMatrix, float sign, bool receiveShadows)
		{
			Gpu::DrawConstants constants;
			constants.Model = world;
			for (int column = 0; column < 3; ++column)
			{
				constants.NormalMatrix[column] = glm::vec4(normalMatrix[column], 0.0f);
			}
			constants.NormalMatrix[0].w = sign;
			constants.NormalMatrix[1].w = receiveShadows ? 1.0f : 0.0f;
			return constants;
		}

		// Opaque materials before masked ones (the cheaper depth pipeline first), then by pipeline state, material
		// and mesh; the scene order breaks ties so that the result never depends on addresses.
		bool OpaqueBefore(const DrawCommand& a, const DrawCommand& b)
		{
			return std::make_tuple(
					   a.Material->Alpha, a.Material->DoubleSided, a.Mirrored, a.MaterialHandle, a.MeshHandle, a.Order)
				< std::make_tuple(
					   b.Material->Alpha, b.Material->DoubleSided, b.Mirrored, b.MaterialHandle, b.MeshHandle, b.Order);
		}

		// Farthest first (painter's order), then the scene order.
		bool TransparentBefore(const DrawCommand& a, const DrawCommand& b)
		{
			if (a.Distance != b.Distance)
			{
				return a.Distance > b.Distance;
			}
			return a.Order < b.Order;
		}

		void AppendSpotShape(const RenderSpotLight& spot, float alpha, DebugDrawList& list)
		{
			const glm::mat4 transform = spot.Transform.Interpolate(alpha);
			const glm::vec3 position = GetPosition(transform);
			const glm::vec3 forward = GetForward(transform);
			const glm::vec4 color = DebugColorOf(spot.Light.Color);
			const float length = spot.Light.Range > 0.0f ? spot.Light.Range : 1.0f;
			const float angle = glm::radians(glm::clamp(spot.Light.OuterConeAngle, 0.0f, MaxSpotAngle));
			const float radius = length * std::tan(angle);
			const glm::vec3 center = position + forward * length;
			list.DrawCircle(center, forward, radius, color);
			const glm::vec3 helper =
				std::abs(forward.y) < 0.999f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
			const glm::vec3 side = glm::normalize(glm::cross(helper, forward));
			const glm::vec3 up = glm::cross(forward, side);
			for (const glm::vec3& offset : { side, -side, up, -up })
			{
				list.DrawLine(position, center + offset * radius, color);
			}
		}
	}

	SceneRenderer::SceneRenderer(GraphicsDevice& device, AssetManager& assets)
		: m_Device(device), m_Assets(assets), m_Resources(CreateScope<RenderResources>(device, assets))
	{
		nvrhi::IDevice& nvrhiDevice = *device.GetNvrhiDevice();
		m_CommandList = nvrhiDevice.createCommandList();
		GB_CORE_VERIFY(m_CommandList != nullptr, "NVRHI could not create the scene renderer's command list");

		Result<nvrhi::BindingLayoutHandle> frameLayout = CreateBindingLayout(
			device,
			MakeBindingLayoutDesc(
				nvrhi::ShaderType::Vertex | nvrhi::ShaderType::Pixel, Gpu::FrameSet,
				{ nvrhi::BindingLayoutItem::ConstantBuffer(Gpu::FrameConstantsSlot),
		          nvrhi::BindingLayoutItem::StructuredBuffer_SRV(Gpu::LightsSlot),
		          nvrhi::BindingLayoutItem::PushConstants(Gpu::DrawConstantsSlot, sizeof(Gpu::DrawConstants)),
		          nvrhi::BindingLayoutItem::Texture_SRV(Gpu::EnvironmentCubeSlot),
		          nvrhi::BindingLayoutItem::Texture_SRV(Gpu::BrdfLutSlot),
		          nvrhi::BindingLayoutItem::Sampler(Gpu::EnvironmentSamplerSlot),
		          nvrhi::BindingLayoutItem::StructuredBuffer_SRV(Gpu::JointPaletteSlot) }));
		GB_CORE_VERIFY(frameLayout.HasValue(), "{}", frameLayout.GetError().Message);
		m_FrameLayout = *frameLayout;

		m_FrameConstants = nvrhiDevice.createBuffer(nvrhi::BufferDesc()
		                                                .setByteSize(sizeof(Gpu::FrameConstants))
		                                                .setIsConstantBuffer(true)
		                                                .setInitialState(nvrhi::ResourceStates::ConstantBuffer)
		                                                .setKeepInitialState(true)
		                                                .setDebugName("Frame constants"));
		m_LightBuffer = nvrhiDevice.createBuffer(nvrhi::BufferDesc()
		                                             .setByteSize(MaxLights * sizeof(Gpu::Light))
		                                             .setStructStride(sizeof(Gpu::Light))
		                                             .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                             .setKeepInitialState(true)
		                                             .setDebugName("Lights"));
		GB_CORE_VERIFY(
			m_FrameConstants != nullptr && m_LightBuffer != nullptr,
			"NVRHI could not create the scene renderer's buffers");
		m_JointBuffer = nvrhiDevice.createBuffer(nvrhi::BufferDesc()
		                                             .setByteSize(MinPaletteCapacity * sizeof(glm::mat4))
		                                             .setStructStride(sizeof(glm::mat4))
		                                             .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                             .setKeepInitialState(true)
		                                             .setDebugName("Joint matrices"));
		GB_CORE_VERIFY(m_JointBuffer != nullptr, "NVRHI could not create the joint buffer");
		m_EnvironmentSampler = nvrhiDevice.createSampler(
			nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::ClampToEdge));
		m_BlackCube = nvrhiDevice.createTexture(nvrhi::TextureDesc()
		                                            .setDimension(nvrhi::TextureDimension::TextureCube)
		                                            .setWidth(1)
		                                            .setHeight(1)
		                                            .setArraySize(6)
		                                            .setFormat(EnvironmentBaker::CubeFormat)
		                                            .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                            .setKeepInitialState(true)
		                                            .setDebugName("Black cube"));
		GB_CORE_VERIFY(
			m_EnvironmentSampler != nullptr && m_BlackCube != nullptr,
			"NVRHI could not create the scene renderer's environment objects");
		m_CommandList->open();
		for (uint32_t face = 0; face < 6; ++face)
		{
			constexpr std::array<uint16_t, 4> Black = {};
			m_CommandList->writeTexture(m_BlackCube, face, 0, Black.data(), sizeof(Black));
		}
		m_CommandList->close();
		nvrhiDevice.executeCommandList(m_CommandList);
		m_BrdfLut = m_Resources->GetBrdfLut();
		const Result<void> bound = BindEnvironment(m_BlackCube);
		GB_CORE_VERIFY(bound.HasValue(), "{}", bound.GetError().Message);

		Result<nvrhi::BindingLayoutHandle> lightingLayout = CreateBindingLayout(
			device,
			MakeBindingLayoutDesc(
				nvrhi::ShaderType::Pixel, Gpu::LightingSet,
				{ nvrhi::BindingLayoutItem::ConstantBuffer(Gpu::ShadowConstantsSlot),
		          nvrhi::BindingLayoutItem::StructuredBuffer_SRV(Gpu::ShadowSlicesSlot),
		          nvrhi::BindingLayoutItem::Texture_SRV(Gpu::CascadeMapsSlot),
		          nvrhi::BindingLayoutItem::Texture_SRV(Gpu::LocalMapsSlot),
		          nvrhi::BindingLayoutItem::Sampler(Gpu::ShadowSamplerSlot),
		          nvrhi::BindingLayoutItem::Texture_SRV(Gpu::OcclusionSlot) }));
		GB_CORE_VERIFY(lightingLayout.HasValue(), "{}", lightingLayout.GetError().Message);
		m_LightingLayout = *lightingLayout;
		m_ShadowConstants = nvrhiDevice.createBuffer(nvrhi::BufferDesc()
		                                                 .setByteSize(sizeof(Gpu::ShadowConstants))
		                                                 .setIsConstantBuffer(true)
		                                                 .setInitialState(nvrhi::ResourceStates::ConstantBuffer)
		                                                 .setKeepInitialState(true)
		                                                 .setDebugName("Shadow constants"));
		m_ShadowSlices = nvrhiDevice.createBuffer(
			nvrhi::BufferDesc()
				.setByteSize((MaxCascades + MaxShadowedLocalLights * 6) * sizeof(Gpu::ShadowSlice))
				.setStructStride(sizeof(Gpu::ShadowSlice))
				.setInitialState(nvrhi::ResourceStates::ShaderResource)
				.setKeepInitialState(true)
				.setDebugName("Shadow slices"));
		m_ShadowSampler = nvrhiDevice.createSampler(
			nvrhi::SamplerDesc().setAllFilters(false).setAllAddressModes(nvrhi::SamplerAddressMode::ClampToEdge));
		GB_CORE_VERIFY(
			m_ShadowConstants != nullptr && m_ShadowSlices != nullptr && m_ShadowSampler != nullptr,
			"NVRHI could not create the scene renderer's shadow objects");

		m_Pipelines = CreateScope<MeshPipelines>(
			device, m_FrameLayout, m_Resources->GetMaterialBindingLayout(), m_LightingLayout);
		m_ShadowPass = CreateScope<ShadowPass>(device, m_Resources->GetMaterialBindingLayout());
		m_MorphPass = CreateScope<MorphPass>(device);
		m_OcclusionPass = CreateScope<AmbientOcclusionPass>(device);
		m_NoOcclusion = nvrhiDevice.createTexture(nvrhi::TextureDesc()
		                                              .setWidth(1)
		                                              .setHeight(1)
		                                              .setFormat(nvrhi::Format::RG16_FLOAT)
		                                              .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                              .setKeepInitialState(true)
		                                              .setDebugName("No ambient occlusion"));
		GB_CORE_VERIFY(m_NoOcclusion != nullptr, "NVRHI could not create the empty occlusion texture");
		m_DepthPrepass = CreateScope<DepthPrepass>(*m_Pipelines);
		m_ForwardPass = CreateScope<ForwardPass>(*m_Pipelines);
		m_SkyboxPass = CreateScope<SkyboxPass>(device, m_FrameLayout);
		m_AutoExposurePass = CreateScope<AutoExposurePass>(device);
		m_BackgroundPass = CreateScope<BackgroundPass>(device);
		m_BloomPass = CreateScope<BloomPass>(device);
		m_TonemapPass = CreateScope<TonemapPass>(device);
		m_DebugLinePass = CreateScope<DebugLinePass>(device);
		m_DebugViewPass = CreateScope<DebugViewPass>(device, m_FrameLayout, m_LightingLayout);
	}

	SceneRenderer::~SceneRenderer() = default;

	Result<void> SceneRenderer::BindEnvironment(nvrhi::ITexture* cube)
	{
		if (cube == m_BoundCube)
		{
			return {};
		}
		Result<nvrhi::BindingSetHandle> set = CreateBindingSet(
			m_Device, m_FrameLayout,
			{ nvrhi::BindingSetItem::ConstantBuffer(Gpu::FrameConstantsSlot, m_FrameConstants),
		      nvrhi::BindingSetItem::StructuredBuffer_SRV(Gpu::LightsSlot, m_LightBuffer),
		      nvrhi::BindingSetItem::PushConstants(Gpu::DrawConstantsSlot, sizeof(Gpu::DrawConstants)),
		      nvrhi::BindingSetItem::Texture_SRV(Gpu::EnvironmentCubeSlot, cube),
		      nvrhi::BindingSetItem::Texture_SRV(Gpu::BrdfLutSlot, m_BrdfLut),
		      nvrhi::BindingSetItem::Sampler(Gpu::EnvironmentSamplerSlot, m_EnvironmentSampler),
		      nvrhi::BindingSetItem::StructuredBuffer_SRV(Gpu::JointPaletteSlot, m_JointBuffer) });
		if (!set)
		{
			return set.GetError();
		}
		m_FrameBindingSet = *set;
		m_BoundCube = cube;
		return {};
	}

	Result<bool> SceneRenderer::PrepareEnvironment(
		const RenderScene& scene, const RenderView& view, float exposure, Gpu::FrameConstants& constants)
	{
		const RenderEnvironment& environment = scene.Environment;
		const GpuEnvironment* baked = nullptr;
		if (environment.Map.IsValid())
		{
			baked = m_Resources->GetEnvironment(environment.Map);
			if (baked == nullptr)
			{
				// Missing or broken, which was reported: lit by the sky rather than black.
				baked = m_Resources->GetEnvironment(EnvironmentMap::SkyHandle);
			}
		}
		if (baked == nullptr)
		{
			if (Result<void> bound = BindEnvironment(m_BlackCube); !bound)
			{
				return bound.GetError();
			}
			return false;
		}
		if (Result<void> bound = BindEnvironment(baked->Radiance); !bound)
		{
			return bound.GetError();
		}
		const float scale = Bounded(environment.Intensity, 0.0f, MaxLuminance, 0.0f) * exposure;
		const float yaw = std::isfinite(environment.Rotation) ? glm::radians(environment.Rotation) : 0.0f;
		const auto lastLevel = static_cast<float>(baked->LevelCount - 1);
		constants.Environment = glm::vec4(scale, std::cos(yaw), std::sin(yaw), lastLevel);
		constants.Skybox = glm::vec4(Bounded(environment.SkyboxBlur, 0.0f, 1.0f, 0.0f) * lastLevel);
		for (size_t index = 0; index < baked->Irradiance.size(); ++index)
		{
			constants.Irradiance[index] = glm::vec4(baked->Irradiance[index], 0.0f);
		}
		// Rays from the eye: the view without its translation.
		constants.SkyFromClip = glm::inverse(view.Projection * glm::mat4(glm::mat3(view.View)));
		return environment.SkyboxVisible;
	}

	const ViewTargets* SceneRenderer::FindViewTargets(uint64_t viewId) const
	{
		const auto found = std::ranges::find(m_Targets, viewId, &TargetSlot::ViewId);
		return found != m_Targets.end() ? &found->Targets : nullptr;
	}

	Result<SceneRenderer::TargetSlot*> SceneRenderer::AcquireTargets(uint64_t viewId, glm::uvec2 size)
	{
		// The targets of views that stopped rendering go (the GPU keeps them until the frames using them are done).
		std::erase_if(m_Targets, [this, viewId](const TargetSlot& slot) {
			return slot.ViewId != viewId && m_RenderCount - slot.LastUsed > TargetIdleRenders;
		});
		auto found = std::ranges::find(m_Targets, viewId, &TargetSlot::ViewId);
		if (found != m_Targets.end() && found->Targets.Size == size)
		{
			found->LastUsed = m_RenderCount;
			return &*found;
		}

		nvrhi::IDevice& device = *m_Device.GetNvrhiDevice();
		ViewTargets targets;
		targets.Size = size;
		targets.SceneColor = device.createTexture(nvrhi::TextureDesc()
		                                              .setWidth(size.x)
		                                              .setHeight(size.y)
		                                              .setFormat(ViewTargets::SceneColorFormat)
		                                              .setIsRenderTarget(true)
		                                              .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                              .setKeepInitialState(true)
		                                              .setDebugName("Scene color"));
		targets.Depth = device.createTexture(nvrhi::TextureDesc()
		                                         .setWidth(size.x)
		                                         .setHeight(size.y)
		                                         .setFormat(ViewTargets::DepthFormat)
		                                         .setIsRenderTarget(true)
		                                         .setInitialState(nvrhi::ResourceStates::DepthWrite)
		                                         .setKeepInitialState(true)
		                                         .setDebugName("Scene depth"));
		targets.Normals = device.createTexture(nvrhi::TextureDesc()
		                                           .setWidth(size.x)
		                                           .setHeight(size.y)
		                                           .setFormat(ViewTargets::NormalFormat)
		                                           .setIsRenderTarget(true)
		                                           .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                           .setKeepInitialState(true)
		                                           .setDebugName("Scene normals"));
		if (!targets.SceneColor || !targets.Depth || !targets.Normals)
		{
			return Error::Format("NVRHI could not create the {}x{} view targets (see the log)", size.x, size.y);
		}
		targets.DepthFramebuffer = device.createFramebuffer(
			nvrhi::FramebufferDesc().addColorAttachment(targets.Normals).setDepthAttachment(targets.Depth));
		targets.SceneFramebuffer = device.createFramebuffer(
			nvrhi::FramebufferDesc().addColorAttachment(targets.SceneColor).setDepthAttachment(targets.Depth));
		targets.SceneColorFramebuffer =
			device.createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(targets.SceneColor));
		if (!targets.DepthFramebuffer || !targets.SceneFramebuffer || !targets.SceneColorFramebuffer)
		{
			return Error::Format("NVRHI could not create the {}x{} view framebuffers (see the log)", size.x, size.y);
		}
		// The exposure carries over a resize; everything else is made for the new size.
		nvrhi::BufferHandle exposure = found != m_Targets.end() ? found->Exposure : nullptr;
		if (!exposure)
		{
			exposure = device.createBuffer(nvrhi::BufferDesc()
			                                   .setByteSize(sizeof(float))
			                                   .setStructStride(sizeof(float))
			                                   .setCanHaveUAVs(true)
			                                   .setInitialState(nvrhi::ResourceStates::ShaderResource)
			                                   .setKeepInitialState(true)
			                                   .setDebugName("Exposure"));
			if (!exposure)
			{
				return Error("NVRHI could not create the view's exposure buffer (see the log)");
			}
		}
		ViewPost post;
		Result<BloomChain> bloom = m_BloomPass->CreateChain(targets.SceneColor, exposure);
		if (!bloom)
		{
			return bloom.GetError();
		}
		post.Bloom = std::move(*bloom);
		Result<nvrhi::BindingSetHandle> tonemap =
			m_TonemapPass->CreateBindings(targets.SceneColor, post.Bloom.GetResult(), exposure);
		if (!tonemap)
		{
			return tonemap.GetError();
		}
		post.TonemapBindings = *tonemap;
		Result<nvrhi::BindingSetHandle> adapt = m_AutoExposurePass->CreateBindings(targets.SceneColor, exposure);
		if (!adapt)
		{
			return adapt.GetError();
		}
		post.ExposureBindings = *adapt;
		Result<nvrhi::BindingSetHandle> background = m_BackgroundPass->CreateBindings(exposure);
		if (!background)
		{
			return background.GetError();
		}
		post.BackgroundBindings = *background;
		Result<nvrhi::BindingSetHandle> debug = m_DebugViewPass->CreateBindings(targets.Depth, targets.Normals);
		if (!debug)
		{
			return debug.GetError();
		}
		post.DebugViewBindings = *debug;

		if (found == m_Targets.end())
		{
			m_Targets.push_back({});
			found = std::prev(m_Targets.end());
			found->ViewId = viewId;
		}
		// A resized view replaces its targets.
		found->Targets = std::move(targets);
		found->Post = std::move(post);
		found->Exposure = std::move(exposure);
		found->LastUsed = m_RenderCount;
		return &*found;
	}

	Result<void> SceneRenderer::PrepareSmaa(TargetSlot& slot, const PostFrame& post, nvrhi::Format targetFormat)
	{
		SmaaChain& chain = slot.Post.Smaa;
		if (!post.AntiAlias && post.DebugView != RenderDebugView::Edges)
		{
			chain = {};
			return {};
		}
		if (chain.TargetFormat == targetFormat && chain.Size == slot.Targets.Size)
		{
			return {};
		}
		if (!m_SmaaPass)
		{
			m_SmaaPass = CreateScope<SmaaPass>(m_Device);
		}
		Result<SmaaChain> created = m_SmaaPass->CreateChain(slot.Targets.Size, targetFormat);
		if (!created)
		{
			return created.GetError();
		}
		chain = std::move(*created);
		return {};
	}

	SceneRenderer::PostFrame
	SceneRenderer::PreparePost(const RenderScene& scene, const RenderView& view, const TargetSlot& slot)
	{
		const PostProcessComponent* settings = view.Post ? &*view.Post : nullptr;
		const PostProcessComponent defaults;
		PostFrame frame;
		TonemapSettings& tonemap = frame.Tonemap;
		tonemap.Operator = scene.Rendering.Tonemap;
		tonemap.PreExposureEV100 = BoundedEV100(view.ExposureEV100, defaults.ExposureEV100);
		if (settings != nullptr)
		{
			if (settings->Exposure == ExposureMode::Manual)
			{
				tonemap.PreExposureEV100 = BoundedEV100(settings->ExposureEV100, defaults.ExposureEV100);
			}
			frame.AutoExposure = settings->Exposure == ExposureMode::Auto;
			if (settings->OverrideTonemapper)
			{
				tonemap.Operator = settings->Tonemap;
			}
			tonemap.ExposureCompensation = Bounded(settings->ExposureCompensation, -16.0f, 16.0f, 0.0f);
			tonemap.BloomIntensity = Bounded(settings->BloomIntensity, 0.0f, 1.0f, 0.0f);
			tonemap.Contrast = Bounded(settings->Contrast, 0.0f, 2.0f, 1.0f);
			tonemap.Saturation = Bounded(settings->Saturation, 0.0f, 2.0f, 1.0f);
			tonemap.Temperature = Bounded(settings->Temperature, -1.0f, 1.0f, 0.0f);
			tonemap.Tint = Bounded(settings->Tint, -1.0f, 1.0f, 0.0f);
		}

		frame.DebugView = view.DebugView.value_or(scene.DebugView);
		frame.AntiAlias = frame.DebugView == RenderDebugView::None
			&& view.AntiAliasing.value_or(scene.AntiAliasing) == AntiAliasingMode::SMAA;
		frame.Time = std::chrono::steady_clock::now();
		if (frame.AutoExposure)
		{
			const float elapsed = view.DeltaTime
				? *view.DeltaTime
				: (slot.LastFrame ? std::chrono::duration<float>(frame.Time - *slot.LastFrame).count() : 0.0f);
			const float low = BoundedEV100(settings->AutoMinEV100, defaults.AutoMinEV100);
			const float high = BoundedEV100(settings->AutoMaxEV100, defaults.AutoMaxEV100);
			frame.MinEV100 = std::min(low, high);
			frame.MaxEV100 = std::max(low, high);
			tonemap.PreExposureEV100 = std::clamp(AutoPreExposureEV100, frame.MinEV100, frame.MaxEV100);
			const bool continuing = slot.Adapting && !view.ResetHistory && slot.HistoryEpoch == scene.HistoryEpoch
				&& slot.ViewHistoryEpoch == view.HistoryEpoch;
			const float step = Bounded(elapsed, 0.0f, MaxAdaptationStep, 0.0f);
			const float speed = Bounded(settings->AdaptationSpeed, 0.0f, 100.0f, defaults.AdaptationSpeed);
			frame.Restart = !continuing;
			frame.Blend = continuing ? 1.0f - std::exp(-step * speed) : 1.0f;
		}
		return frame;
	}

	Result<float> SceneRenderer::ReadExposureEV100(uint64_t viewId)
	{
		const auto found = std::ranges::find(m_Targets, viewId, &TargetSlot::ViewId);
		if (found == m_Targets.end())
		{
			return Error("the view was not rendered recently");
		}
		Result<Buffer> bytes = m_Device.ReadbackBuffer(found->Exposure, 0, sizeof(float));
		if (!bytes)
		{
			return bytes.GetError();
		}
		float value = 0.0f;
		std::memcpy(&value, bytes->Data(), sizeof(value));
		return value;
	}

	PackedLights
	SceneRenderer::PackLights(const RenderScene& scene, float alpha, float exposure, const Frustum* frustum)
	{
		PackedLights packed;
		const auto add = [&](const Gpu::Light& light) {
			// One broken light must not turn everything it touches black.
			if (!IsFinite(light.PositionType) || !IsFinite(light.Color))
			{
				return;
			}
			if (packed.Lights.size() >= MaxLights)
			{
				++packed.Dropped;
				return;
			}
			packed.Lights.push_back(light);
		};
		// How far a light's sphere reaches into the view, as a share of its range: 1 when the light itself is in view,
		// 0 at the edge of the view; negative when the light is culled.
		const auto presenceOf = [&](const glm::vec3& position, float range) {
			if (frustum == nullptr || range <= 0.0f)
			{
				return 1.0f;
			}
			if (!frustum->Intersects(position, range))
			{
				++packed.Culled;
				return -1.0f;
			}
			float inside = range;
			for (const glm::vec4& plane : frustum->Planes)
			{
				inside = std::min(inside, glm::dot(glm::vec3(plane), position) + plane.w + range);
			}
			return std::max(inside, 0.0f) / range;
		};
		const auto addLocal = [&](PackedLights::LocalCaster caster) {
			caster.Strength =
				glm::dot(glm::vec3(packed.Lights[caster.Index].Color), glm::vec3(0.2126f, 0.7152f, 0.0722f));
			if (caster.Strength > 0.0f)
			{
				packed.LocalCasters.push_back(caster);
			}
		};
		float sunStrength = 0.0f;
		for (const RenderDirectionalLight& directional : scene.DirectionalLights)
		{
			const glm::mat4 transform = directional.Transform.Interpolate(alpha);
			Gpu::Light light;
			light.PositionType = glm::vec4(GetPosition(transform), static_cast<float>(Gpu::LightType::Directional));
			light.DirectionRange = glm::vec4(GetForward(transform), 0.0f);
			light.Color =
				glm::vec4(directional.Light.Color * std::max(directional.Light.Illuminance, 0.0f) * exposure, 0.0f);
			const size_t before = packed.Lights.size();
			add(light);
			const float strength = glm::dot(glm::vec3(light.Color), glm::vec3(0.2126f, 0.7152f, 0.0722f));
			if (directional.Light.CastShadows && packed.Lights.size() > before && strength > sunStrength)
			{
				sunStrength = strength;
				packed.Sun = &directional;
				packed.SunIndex = static_cast<uint32_t>(before);
			}
		}
		for (const RenderSpotLight& spot : scene.SpotLights)
		{
			const glm::mat4 transform = spot.Transform.Interpolate(alpha);
			const float range = std::max(spot.Light.Range, 0.0f);
			const float presence = presenceOf(GetPosition(transform), range);
			if (presence < 0.0f)
			{
				continue;
			}
			const float outer = glm::radians(glm::clamp(spot.Light.OuterConeAngle, 0.0f, MaxSpotAngle));
			const float inner =
				std::min(glm::radians(glm::clamp(spot.Light.InnerConeAngle, 0.0f, MaxSpotAngle)), outer);
			const float cosOuter = std::cos(outer);
			const float cosInner = std::cos(inner);
			Gpu::Light light;
			light.PositionType = glm::vec4(GetPosition(transform), static_cast<float>(Gpu::LightType::Spot));
			light.DirectionRange = glm::vec4(GetForward(transform), range);
			light.Color = glm::vec4(
				spot.Light.Color * (std::max(spot.Light.Intensity, 0.0f) / LumensPerCandela) * exposure, 0.0f);
			light.Spot = glm::vec4(cosOuter, 1.0f / std::max(cosInner - cosOuter, 1e-4f), 0.0f, 0.0f);
			const size_t before = packed.Lights.size();
			add(light);
			if (spot.Light.CastShadows && packed.Lights.size() > before)
			{
				addLocal({ .Index = static_cast<uint32_t>(before),
				           .Spot = true,
				           .Position = GetPosition(transform),
				           .Direction = GetForward(transform),
				           .Range = range,
				           .Presence = presence,
				           .OuterAngle = outer,
				           .Filter = spot.Light.Filter,
				           .Softness = spot.Light.ShadowSoftness,
				           .SourceRadius = spot.Light.SourceRadius });
			}
		}
		for (const RenderPointLight& point : scene.PointLights)
		{
			const glm::mat4 transform = point.Transform.Interpolate(alpha);
			const float range = std::max(point.Light.Range, 0.0f);
			const float presence = presenceOf(GetPosition(transform), range);
			if (presence < 0.0f)
			{
				continue;
			}
			Gpu::Light light;
			light.PositionType = glm::vec4(GetPosition(transform), static_cast<float>(Gpu::LightType::Point));
			light.DirectionRange = glm::vec4(0.0f, 0.0f, -1.0f, range);
			light.Color = glm::vec4(
				point.Light.Color * (std::max(point.Light.Intensity, 0.0f) / LumensPerCandela) * exposure, 0.0f);
			const size_t before = packed.Lights.size();
			add(light);
			if (point.Light.CastShadows && packed.Lights.size() > before)
			{
				addLocal({ .Index = static_cast<uint32_t>(before),
				           .Position = GetPosition(transform),
				           .Range = range,
				           .Presence = presence,
				           .Filter = point.Light.Filter,
				           .Softness = point.Light.ShadowSoftness,
				           .SourceRadius = point.Light.SourceRadius });
			}
		}
		return packed;
	}

	void SceneRenderer::AppendDebugShapes(
		const RenderScene& scene, DebugShapes shapes, float alpha, float aspectRatio, DebugDrawList& list)
	{
		if (HasFlag(shapes, DebugShapes::Lights))
		{
			for (const RenderDirectionalLight& directional : scene.DirectionalLights)
			{
				const glm::mat4 transform = directional.Transform.Interpolate(alpha);
				const glm::vec3 position = GetPosition(transform);
				const glm::vec3 forward = GetForward(transform);
				const glm::vec4 color = DebugColorOf(directional.Light.Color);
				list.DrawCircle(position, forward, 0.25f, color);
				list.DrawLine(position, position + forward, color);
			}
			for (const RenderPointLight& point : scene.PointLights)
			{
				const glm::vec3 position = GetPosition(point.Transform.Interpolate(alpha));
				const glm::vec4 color = DebugColorOf(point.Light.Color);
				list.DrawSphere(position, 0.1f, color);
				if (point.Light.Range > 0.0f)
				{
					list.DrawSphere(position, point.Light.Range, color);
				}
			}
			for (const RenderSpotLight& spot : scene.SpotLights)
			{
				AppendSpotShape(spot, alpha, list);
			}
		}
		if (HasFlag(shapes, DebugShapes::Cameras))
		{
			for (const RenderCamera& camera : scene.Cameras)
			{
				CameraComponent shown = camera.Camera;
				shown.Far = std::min(shown.Far, shown.Near + MaxDebugFrustumDepth);
				const glm::mat4 view = glm::inverse(camera.Transform.Interpolate(alpha));
				list.DrawFrustum(MakeProjection(shown, aspectRatio) * view, glm::vec4(0.8f, 0.8f, 0.8f, 1.0f));
			}
		}
	}

	std::optional<SceneRenderer::PosedMesh>
	SceneRenderer::PoseMesh(const RenderPose* pose, const GpuMesh& mesh, float alpha)
	{
		const MeshSkin& skin = *mesh.Skin;
		const Ref<Skeleton> skeleton = m_Assets.GetAsset<Skeleton>(skin.Skeleton);
		if (skeleton == nullptr || skeleton->GetJointCount() != skin.InverseBind.size())
		{
			return std::nullopt;
		}
		std::vector<JointPose> locals = skeleton->GetRestPose();
		if (pose != nullptr && pose->Skeleton == skin.Skeleton && pose->Current.size() == locals.size()
		    && pose->Previous.size() == locals.size())
		{
			for (size_t joint = 0; joint < locals.size(); ++joint)
			{
				const JointPose& from = pose->Previous[joint];
				const JointPose& to = pose->Current[joint];
				locals[joint] = from == to || alpha >= 1.0f
					? to
					: JointPose{ glm::mix(from.Translation, to.Translation, alpha),
					             glm::slerp(from.Rotation, to.Rotation, alpha), glm::mix(from.Scale, to.Scale, alpha) };
			}
		}
		std::vector<glm::mat4> model(locals.size());
		ComputeModelMatrices(*skeleton, locals, model);

		PosedMesh posed;
		posed.JointOffset = static_cast<uint32_t>(m_Palette.size());
		size_t used = 0;
		size_t mirrored = 0;
		for (size_t joint = 0; joint < model.size(); ++joint)
		{
			model[joint] = model[joint] * skin.InverseBind[joint];
			if (!skin.JointBounds[joint].IsEmpty())
			{
				++used;
				mirrored += glm::determinant(glm::mat3(model[joint])) < 0.0f ? 1 : 0;
			}
		}
		m_Palette.insert(m_Palette.end(), model.begin(), model.end());
		posed.Bounds = MeshUtils::ComputePosedBounds(skin, model);
		// A draw has one front side: a clip that flips a character flips all of it, and in a rig with mirrored limbs
		// the bind matrices undo the mirroring.
		posed.Mirrored = mirrored * 2 > used;
		return posed;
	}

	Result<void> SceneRenderer::PrepareJointPalette()
	{
		nvrhi::IDevice& device = *m_Device.GetNvrhiDevice();
		const size_t needed = m_Palette.size() * sizeof(glm::mat4);
		if (needed > m_JointBuffer->getDesc().byteSize)
		{
			size_t size = m_JointBuffer->getDesc().byteSize;
			while (size < needed)
			{
				size *= 2;
			}
			nvrhi::BufferDesc desc = m_JointBuffer->getDesc();
			desc.setByteSize(size);
			nvrhi::BufferHandle grown = device.createBuffer(desc);
			if (!grown)
			{
				return Error::Format("NVRHI could not create a joint buffer of {} bytes (see the log)", size);
			}
			m_JointBuffer = grown;
			// The frame binding set holds the buffer: make it again.
			nvrhi::ITexture* cube = m_BoundCube;
			m_BoundCube = nullptr;
			if (Result<void> bound = BindEnvironment(cube); !bound)
			{
				return bound;
			}
		}
		return m_ShadowPass->SetJointPalette(m_JointBuffer);
	}

	void SceneRenderer::AddMesh(
		AssetHandle meshHandle, const glm::mat4& world, int32_t submeshIndex,
		std::span<const AssetHandle> materialOverrides, bool castShadows, bool receiveShadows, const RenderView& view,
		const Frustum& frustum, bool collectBounds, SceneRenderStats& stats, const PosedMesh* posed, int32_t morph)
	{
		const GpuMesh* mesh = m_Resources->GetMesh(meshHandle);
		if (mesh == nullptr)
		{
			return;
		}
		const glm::mat3 linear(world);
		const float determinant = glm::determinant(linear);
		if (determinant == 0.0f || !std::isfinite(determinant))
		{
			return; // a zero scale: nothing to see
		}
		const glm::mat3 normalMatrix = glm::transpose(glm::inverse(linear));
		const float sign = determinant < 0.0f ? -1.0f : 1.0f;
		const Gpu::DrawConstants constants = MakeDrawConstants(world, normalMatrix, sign, receiveShadows);

		uint32_t first = 0;
		auto count = static_cast<uint32_t>(mesh->Submeshes.size());
		if (submeshIndex >= 0)
		{
			if (static_cast<size_t>(submeshIndex) >= mesh->Submeshes.size())
			{
				if (m_ReportedSubmeshes.insert(meshHandle).second)
				{
					GB_CORE_WARN(
						"Renderer: mesh {} has {} submeshes; a MeshRenderer asks for submesh {}", meshHandle.ToString(),
						mesh->Submeshes.size(), submeshIndex);
				}
				return;
			}
			first = static_cast<uint32_t>(submeshIndex);
			count = 1;
		}

		// How far the morph targets move vertices, and with it every box around them.
		AABB moved{ glm::vec3(0.0f), glm::vec3(0.0f) };
		AABB posedBounds = posed != nullptr ? posed->Bounds : AABB{};
		const bool cached = morph >= 0 && m_Morphs[static_cast<size_t>(morph)].Cache != nullptr;
		if (cached)
		{
			// The cache says where the vertices are; for a skinned mesh, how far that is from where they were bound.
			if (posed != nullptr)
			{
				const AABB& bounds = m_Morphs[static_cast<size_t>(morph)].CacheBounds;
				posedBounds = MeshUtils::ComputePosedBounds(
					*mesh->Skin, std::span(m_Palette).subspan(posed->JointOffset, mesh->Skin->InverseBind.size()),
					AABB{ bounds.Min - mesh->Bounds.Max, bounds.Max - mesh->Bounds.Min });
			}
		}
		else if (morph >= 0)
		{
			const std::vector<float>& weights = m_Morphs[static_cast<size_t>(morph)].Weights;
			for (size_t target = 0; target < weights.size(); ++target)
			{
				MeshUtils::AddMorphOffset(moved, mesh->Morphs[target].Bounds, weights[target]);
			}
			if (posed != nullptr)
			{
				posedBounds = MeshUtils::ComputePosedBounds(
					*mesh->Skin, std::span(m_Palette).subspan(posed->JointOffset, mesh->Skin->InverseBind.size()),
					moved);
			}
		}

		for (uint32_t index = first; index < first + count; ++index)
		{
			const Submesh& submesh = mesh->Submeshes[index];
			const uint32_t slot = submesh.MaterialSlot;
			AssetHandle materialHandle = slot < materialOverrides.size() && materialOverrides[slot].IsValid()
				? materialOverrides[slot]
				: mesh->Materials[slot];
			if (!materialHandle.IsValid())
			{
				materialHandle = Material::DefaultHandle;
			}
			// Asked for before culling: what the scene uses stays on the GPU while it is out of view (RenderResources
			// releases what nobody asks for).
			const GpuMaterial& material = m_Resources->GetMaterial(materialHandle);
			DrawCommand draw;
			const AABB local = cached ? m_Morphs[static_cast<size_t>(morph)].CacheBounds
									  : AABB{ submesh.Bounds.Min + moved.Min, submesh.Bounds.Max + moved.Max };
			draw.Bounds = (posed != nullptr ? posedBounds : local).Transformed(world);
			draw.Mesh = mesh;
			draw.Positions = mesh->Positions;
			draw.Attributes = mesh->Attributes;
			draw.Morph = morph;
			draw.SubmeshIndex = index;
			draw.Material = &material;
			draw.MeshHandle = meshHandle;
			draw.MaterialHandle = materialHandle;
			draw.Constants = constants;
			if (posed != nullptr)
			{
				draw.Skinned = true;
				draw.Constants.JointOffset = posed->JointOffset;
			}
			draw.Constants.NormalMatrix[2].w = material.Alpha != AlphaMode::Blend ? 1.0f : 0.0f;
			draw.Mirrored = (determinant < 0.0f) != (posed != nullptr && posed->Mirrored);
			// The view-space depth of the bounds' center: the sort distance of perspective and orthographic views.
			draw.Distance = -(view.View * glm::vec4(draw.Bounds.GetCenter(), 1.0f)).z;
			draw.Order = m_NextOrder++;
			// What is out of view can still throw a shadow into it. Blended surfaces cast none.
			if (castShadows && material.Alpha != AlphaMode::Blend)
			{
				m_Casters.push_back(draw);
			}
			if (!frustum.Intersects(draw.Bounds))
			{
				++stats.CulledDraws;
				continue;
			}
			if (morph >= 0)
			{
				m_Morphs[static_cast<size_t>(morph)].Visible = true;
			}
			(material.Alpha == AlphaMode::Blend ? m_Draws.Transparent : m_Draws.Opaque).push_back(draw);
			if (collectBounds)
			{
				m_Bounds.push_back(draw.Bounds);
			}
		}
	}

	void SceneRenderer::BuildDrawList(
		const RenderScene& scene, const RenderView& view, float alpha, const Frustum& frustum, bool collectBounds,
		SceneRenderStats& stats)
	{
		m_Draws.Clear();
		m_Bounds.clear();
		m_Casters.clear();
		m_CasterBounds.clear();
		m_Palette.clear();
		m_Morphs.clear();
		m_NextOrder = 0;
		// Skinned meshes of one animator share their matrices.
		std::map<std::pair<int32_t, AssetHandle>, std::optional<PosedMesh>> posedMeshes;
		for (const RenderDrawItem& item : scene.DrawItems)
		{
			++stats.DrawItems;
			const glm::mat4 world = item.Transform.Interpolate(alpha);
			if (m_Assets.GetType(item.Mesh) == AssetType::Model)
			{
				const Ref<Model> model = m_Resources->GetModel(item.Mesh);
				if (model == nullptr)
				{
					continue;
				}
				// A model draws every submesh of every node's mesh with the mesh's materials: a submesh index or a
				// material slot means nothing across the meshes of a model.
				if ((item.SubmeshIndex >= 0 || !item.MaterialOverrides.empty())
				    && m_ReportedModelOptions.insert(item.Mesh).second)
				{
					GB_CORE_WARN(
						"Renderer: model {} is drawn with a SubmeshIndex or MaterialOverrides, which apply to meshes "
						"only; they are ignored (reported once)",
						item.Mesh.ToString());
				}
				for (size_t index = 0; index < model->GetNodes().size(); ++index)
				{
					const ModelNode& node = model->GetNodes()[index];
					if (!node.Mesh.IsValid())
					{
						continue;
					}
					glm::mat4 nodeWorld = world * node.ModelTransform;
					std::optional<PosedMesh> posed;
					if (node.Skin >= 0)
					{
						const GpuMesh* mesh = m_Resources->GetMesh(node.Mesh);
						if (mesh != nullptr && mesh->Skin)
						{
							posed = PoseMesh(nullptr, *mesh, alpha);
						}
						// Skinned vertices are in the animator's space, not the node's (D-116).
						const int32_t anchor = model->GetAnimators()[static_cast<size_t>(node.Skin)].Node;
						nodeWorld =
							anchor >= 0 ? world * model->GetNodes()[static_cast<size_t>(anchor)].ModelTransform : world;
					}
					// A model drawn whole has the weights its nodes start with.
					int32_t morph = -1;
					if (const GpuMesh* mesh = m_Resources->GetMesh(node.Mesh);
					    mesh != nullptr && mesh->MorphDeltas != nullptr)
					{
						morph = RequestMorph(
							{ item.Entity, node.Mesh, static_cast<uint32_t>(index) }, *mesh,
							MeshUtils::ResolveMorphWeights(mesh->MorphWeights, node.MorphWeights));
					}
					AddMesh(
						node.Mesh, nodeWorld, -1, {}, item.CastShadows, item.ReceiveShadows, view, frustum,
						collectBounds, stats, posed ? &*posed : nullptr, morph);
				}
				continue;
			}
			const RenderPose* pose = item.Pose >= 0 ? &scene.Poses[static_cast<size_t>(item.Pose)] : nullptr;
			const PosedMesh* posed = nullptr;
			if (const GpuMesh* mesh = m_Resources->GetMesh(item.Mesh); mesh != nullptr && mesh->Skin)
			{
				const auto [entry, added] = posedMeshes.try_emplace({ item.Pose, item.Mesh });
				if (added)
				{
					entry->second = PoseMesh(pose, *mesh, alpha);
				}
				posed = entry->second ? &*entry->second : nullptr;
			}
			int32_t morph = -1;
			const GpuMesh* deformed = m_Resources->GetMesh(item.Mesh);
			if (deformed != nullptr && item.Cache)
			{
				morph = RequestCache(item, *deformed, alpha);
			}
			if (const GpuMesh* mesh = deformed; morph < 0 && mesh != nullptr && mesh->MorphDeltas != nullptr)
			{
				std::vector<float> weights = MeshUtils::ResolveMorphWeights(mesh->MorphWeights, item.MorphCurrent);
				if (alpha < 1.0f && item.MorphPrevious != item.MorphCurrent)
				{
					const std::vector<float> from =
						MeshUtils::ResolveMorphWeights(mesh->MorphWeights, item.MorphPrevious);
					for (size_t target = 0; target < weights.size(); ++target)
					{
						weights[target] = glm::mix(from[target], weights[target], alpha);
					}
				}
				morph = RequestMorph({ item.Entity, item.Mesh, 0 }, *mesh, std::move(weights));
			}
			// Skinned vertices are in the space of the animator's entity; a mesh that has lost its animator stands in
			// the rest pose where its own entity is.
			AddMesh(
				item.Mesh, posed != nullptr && pose != nullptr ? pose->Transform.Interpolate(alpha) : world,
				item.SubmeshIndex, item.MaterialOverrides, item.CastShadows, item.ReceiveShadows, view, frustum,
				collectBounds, stats, posed, morph);
		}
		std::ranges::sort(m_Draws.Opaque, OpaqueBefore);
		std::ranges::sort(m_Draws.Transparent, TransparentBefore);
		std::ranges::sort(m_Casters, OpaqueBefore);
		for (const DrawCommand& caster : m_Casters)
		{
			m_CasterBounds.push_back(caster.Bounds);
		}
		stats.DrawCalls = static_cast<uint32_t>(m_Draws.Opaque.size() + m_Draws.Transparent.size());
	}

	int32_t SceneRenderer::RequestMorph(const MorphInstance& instance, const GpuMesh& mesh, std::vector<float> weights)
	{
		if (std::ranges::all_of(weights, [](float weight) { return weight == 0.0f; }))
		{
			return -1;
		}
		m_Morphs.push_back({ instance, &mesh, std::move(weights), nullptr, {}, {} });
		return static_cast<int32_t>(m_Morphs.size() - 1);
	}

	int32_t SceneRenderer::RequestCache(const RenderDrawItem& item, const GpuMesh& mesh, float alpha)
	{
		const RenderVertexCache& playback = *item.Cache;
		const Ref<VertexCache> cache = m_Assets.GetType(playback.Cache) == AssetType::VertexCache
			? m_Assets.GetAsset<VertexCache>(playback.Cache)
			: nullptr;
		const uint64_t visible = m_Device.GetInfo().Limits.MaxStorageBufferRange;
		std::string problem;
		if (cache == nullptr)
		{
			problem = "it cannot be loaded";
		}
		else if (cache->GetVertexCount() != mesh.SourceVertexCount)
		{
			problem =
				std::format("it has {} vertices and the mesh {}", cache->GetVertexCount(), mesh.SourceVertexCount);
		}
		else if (uint64_t{ mesh.VertexCount } * sizeof(Gpu::VertexAttributes) > visible)
		{
			problem = "the mesh is larger than this graphics device shows a shader at once";
		}
		if (!problem.empty())
		{
			if (m_ReportedCaches.insert(playback.Cache).second)
			{
				GB_CORE_WARN(
					"Renderer: the vertex cache {} is not drawn: {} (reported once)", playback.Cache.ToString(),
					problem);
			}
			return -1;
		}
		// Between the ticks the time goes the short way round a loop.
		const double duration = cache->GetDuration(playback.Loop);
		double step = playback.Time - playback.PreviousTime;
		if (playback.Loop && std::abs(step) > 0.5 * duration)
		{
			step -= std::copysign(duration, step);
		}
		const VertexCacheSample sample = SampleVertexCache(
			playback.PreviousTime + step * static_cast<double>(alpha), cache->GetFrameCount(), cache->GetFrameRate(),
			playback.Loop);
		AABB bounds = cache->GetFrameBounds(sample.From);
		bounds.Expand(cache->GetFrameBounds(sample.To));
		m_Morphs.push_back({ { item.Entity, item.Mesh, 0 }, &mesh, {}, cache, sample, bounds });
		return static_cast<int32_t>(m_Morphs.size() - 1);
	}

	Result<void> SceneRenderer::PrepareMorphs(const ShadowFrame& shadows)
	{
		std::vector<bool> needed(m_Morphs.size());
		for (size_t index = 0; index < m_Morphs.size(); ++index)
		{
			needed[index] = m_Morphs[index].Visible;
		}
		for (const ShadowMapDraw& map : shadows.Maps)
		{
			for (const uint32_t caster : map.Casters)
			{
				if (m_Casters[caster].Morph >= 0)
				{
					needed[static_cast<size_t>(m_Casters[caster].Morph)] = true;
				}
			}
		}
		std::vector<MorphStreams> streams(m_Morphs.size());
		for (size_t index = 0; index < m_Morphs.size(); ++index)
		{
			if (!needed[index])
			{
				continue;
			}
			const MorphRequest& request = m_Morphs[index];
			Result<MorphStreams> added = request.Cache != nullptr
				? m_MorphPass->AddCache(request.Instance, *request.Mesh, request.Cache, request.Sample)
				: m_MorphPass->Add(request.Instance, *request.Mesh, request.Weights);
			if (!added)
			{
				return added.GetError();
			}
			streams[index] = *added;
		}
		for (std::vector<DrawCommand>* draws : { &m_Draws.Opaque, &m_Draws.Transparent, &m_Casters })
		{
			for (DrawCommand& draw : *draws)
			{
				if (draw.Morph >= 0 && streams[static_cast<size_t>(draw.Morph)].Positions != nullptr)
				{
					draw.Positions = streams[static_cast<size_t>(draw.Morph)].Positions;
					draw.Attributes = streams[static_cast<size_t>(draw.Morph)].Attributes;
				}
			}
		}
		return {};
	}

	SceneRenderer::ShadowFrame SceneRenderer::PlanShadows(
		const RenderScene& scene, const RenderView& view, float alpha, const PackedLights& lights,
		RenderDebugView debugView) const
	{
		const ShadowSettings settings = BoundedShadowSettings(scene.Shadows);
		ShadowFrame frame;
		frame.Constants.Bias = glm::vec4(settings.ConstantBias, settings.SlopeBias, settings.NormalBias, 0.0f);
		frame.Constants.Samples = glm::uvec4(settings.FilterSamples, settings.BlockerSamples, 0, 0);
		if (!settings.Enabled)
		{
			return frame;
		}
		// Without casters there is nothing to look up, unless the maps themselves are to be shown.
		const bool shown = debugView == RenderDebugView::Cascades || debugView == RenderDebugView::ShadowMap;
		if (lights.Sun != nullptr && (!m_Casters.empty() || shown))
		{
			const glm::vec3 direction = GetForward(lights.Sun->Transform.Interpolate(alpha));
			frame.Cascades = ComputeCascades(view.View, view.Projection, direction, settings, m_CasterBounds);
		}
		if (!frame.Cascades.empty())
		{
			const DirectionalLightComponent& sun = lights.Sun->Light;
			const float softness = Bounded(sun.ShadowSoftness, 0.0f, 10.0f, DirectionalLightComponent{}.ShadowSoftness);
			const float diameter =
				Bounded(sun.LightAngularDiameter, 0.0f, 30.0f, DirectionalLightComponent{}.LightAngularDiameter);
			const float end = frame.Cascades.back().SplitFar;
			frame.Constants.SunDirection = glm::vec4(-GetForward(lights.Sun->Transform.Interpolate(alpha)), 0.0f);
			frame.Constants.Sun = glm::vec4(
				static_cast<float>(frame.Cascades.size()), static_cast<float>(sun.Filter), softness,
				std::tan(0.5f * glm::radians(diameter)));
			frame.Constants.Range = glm::vec4(settings.CascadeBlend, end * (1.0f - settings.DistanceFade), end, 0.0f);
			frame.Requirements.Cascades = static_cast<uint32_t>(frame.Cascades.size());
			frame.Requirements.CascadeResolution = settings.Resolution;
			frame.Requirements.CascadeFormat =
				settings.DepthFormat == ShadowDepthFormat::D16 ? nvrhi::Format::D16 : nvrhi::Format::D32;
			const float depthStep = settings.DepthFormat == ShadowDepthFormat::D16 ? 1.0f / 65535.0f : 0.0f;
			for (uint32_t index = 0; index < frame.Cascades.size(); ++index)
			{
				const ShadowCascade& cascade = frame.Cascades[index];
				frame.Slices.push_back(
					{ cascade.WorldToShadow,
				      glm::vec4(cascade.TexelSize, cascade.DepthRange, cascade.SplitFar, depthStep) });
				frame.Maps.push_back({ false, index, cascade.WorldToShadow, cascade.Casters });
			}
			frame.LightShadows.push_back({ lights.SunIndex, glm::vec4(0.0f), 1.0f });
		}
		PlanLocalShadows(frame, settings, view, lights);
		return frame;
	}

	void SceneRenderer::PlanLocalShadows(
		ShadowFrame& frame, const ShadowSettings& settings, const RenderView& view, const PackedLights& lights) const
	{
		if (settings.MaxLocalLights == 0 || m_Casters.empty())
		{
			return;
		}
		// The budget goes to the lights that matter most to this view: bright, near the camera and well within the
		// view.
		const glm::vec3 eye = view.GetPosition();
		std::vector<std::pair<float, const PackedLights::LocalCaster*>> ranked;
		for (const PackedLights::LocalCaster& light : lights.LocalCasters)
		{
			const glm::vec3 away = light.Position - eye;
			ranked.emplace_back(light.Strength * light.Presence / std::max(glm::dot(away, away), 1.0f), &light);
		}
		std::ranges::stable_sort(ranked, std::ranges::greater{}, [](const auto& entry) { return entry.first; });

		// One more than the budget: how much of a shadow shows depends on the best light left out.
		std::vector<std::tuple<float, const PackedLights::LocalCaster*, LocalShadow>> kept;
		float leftOut = 0.0f;
		for (const auto& [score, light] : ranked)
		{
			LocalShadow shadow = light->Spot
				? ComputeSpotShadow(
					  light->Position, light->Direction, light->OuterAngle, light->Range, settings.LocalResolution,
					  m_CasterBounds)
				: ComputePointShadow(light->Position, light->Range, settings.LocalResolution, m_CasterBounds);
			// A light with nothing to cast within reach needs no maps and leaves the budget to the next one.
			if (std::ranges::all_of(shadow.Faces, [](const LocalShadowFace& face) { return face.Casters.empty(); }))
			{
				continue;
			}
			if (kept.size() == settings.MaxLocalLights)
			{
				leftOut = score;
				break;
			}
			kept.emplace_back(score, light, std::move(shadow));
		}

		const Frustum seen = Frustum::FromViewProjection(view.Projection * view.View);
		uint32_t layers = 0;
		frame.Slices.resize(MaxCascades);
		for (auto& [score, light, shadow] : kept)
		{
			const float strength = LocalShadowStrength(score, leftOut);
			if (strength <= 0.0f)
			{
				continue;
			}
			frame.LightShadows.push_back(
				{ light->Index,
			      glm::vec4(
					  static_cast<float>(MaxCascades + layers), static_cast<float>(light->Filter),
					  Bounded(light->Softness, 0.0f, 10.0f, PointLightComponent{}.ShadowSoftness),
					  Bounded(light->SourceRadius, 0.0f, 10.0f, PointLightComponent{}.SourceRadius)),
			      strength });
			frame.Locals.push_back(std::move(shadow));
			const LocalShadow& drawn = frame.Locals.back();
			for (const LocalShadowFace& face : drawn.Faces)
			{
				frame.Slices.push_back(
					{ face.WorldToShadow, glm::vec4(drawn.TexelPerDistance, face.NearestCaster, 0.0f, 0.0f) });
				// Most of a point light's maps are out of view most of the time: nothing looks them up.
				if (LightsView(face, light->Position, light->Range, seen))
				{
					frame.Maps.push_back({ true, layers, face.WorldToShadow, face.Casters });
				}
				++layers;
			}
		}
		frame.Requirements.LocalLayers = layers;
		frame.Requirements.LocalResolution = settings.LocalResolution;
	}

	Result<bool> SceneRenderer::PrepareOcclusion(TargetSlot& slot, const AmbientOcclusionSettings& settings)
	{
		if (!settings.Enabled || settings.Intensity <= 0.0f || m_Draws.Opaque.empty())
		{
			return false;
		}
		OcclusionChain& chain = slot.Post.Occlusion;
		if (!chain.Raw.Texture || chain.HalfResolution != settings.HalfResolution)
		{
			Result<OcclusionChain> created = m_OcclusionPass->CreateChain(
				slot.Targets.Depth, slot.Targets.Normals, slot.Targets.Size, settings.HalfResolution);
			if (!created)
			{
				return created.GetError();
			}
			chain = std::move(*created);
			// The lighting set names the old result.
			slot.Post.LightingBindings = nullptr;
		}
		return true;
	}

	Result<void> SceneRenderer::BindLighting(TargetSlot& slot)
	{
		nvrhi::ITexture* cascadeMaps = m_ShadowPass->GetCascadeMaps();
		nvrhi::ITexture* localMaps = m_ShadowPass->GetLocalMaps();
		if (slot.Post.LightingBindings && slot.Post.CascadeMaps == cascadeMaps && slot.Post.LocalMaps == localMaps)
		{
			return {};
		}
		Result<nvrhi::BindingSetHandle> set = CreateBindingSet(
			m_Device, m_LightingLayout,
			{ nvrhi::BindingSetItem::ConstantBuffer(Gpu::ShadowConstantsSlot, m_ShadowConstants),
		      nvrhi::BindingSetItem::StructuredBuffer_SRV(Gpu::ShadowSlicesSlot, m_ShadowSlices),
		      nvrhi::BindingSetItem::Texture_SRV(Gpu::CascadeMapsSlot, cascadeMaps),
		      nvrhi::BindingSetItem::Texture_SRV(Gpu::LocalMapsSlot, localMaps),
		      nvrhi::BindingSetItem::Sampler(Gpu::ShadowSamplerSlot, m_ShadowSampler),
		      nvrhi::BindingSetItem::Texture_SRV(
				  Gpu::OcclusionSlot,
				  slot.Post.Occlusion.Raw.Texture ? slot.Post.Occlusion.GetResult() : m_NoOcclusion.Get()) });
		if (!set)
		{
			return set.GetError();
		}
		slot.Post.LightingBindings = *set;
		slot.Post.CascadeMaps = cascadeMaps;
		slot.Post.LocalMaps = localMaps;
		return {};
	}

	Result<SceneRenderStats>
	SceneRenderer::Render(const RenderScene& scene, const RenderView& view, float alpha, nvrhi::IFramebuffer* target)
	{
		if (target == nullptr)
		{
			return Error("the scene renderer needs a target framebuffer");
		}
		const nvrhi::FramebufferDesc& targetDesc = target->getDesc();
		const nvrhi::FramebufferInfoEx& targetInfo = target->getFramebufferInfo();
		if (targetDesc.colorAttachments.size() != 1 || targetDesc.depthAttachment.valid())
		{
			return Error("the scene renderer's target needs one color attachment and no depth attachment");
		}
		if (targetInfo.width == 0 || targetInfo.height == 0 || targetInfo.sampleCount != 1)
		{
			return Error("the scene renderer's target must be single-sampled and not empty");
		}
		++m_RenderCount;
		m_Resources->BeginFrame();
		m_MorphPass->BeginRender();
		const glm::uvec2 size(targetInfo.width, targetInfo.height);
		Result<TargetSlot*> slot = AcquireTargets(view.ViewId, size);
		if (!slot)
		{
			return slot.GetError();
		}
		const PostFrame post = PreparePost(scene, view, **slot);
		if (Result<void> prepared = PrepareSmaa(**slot, post, targetInfo.colorFormats[0]); !prepared)
		{
			return prepared.GetError();
		}

		SceneRenderStats stats;
		const glm::mat4 viewProjection = view.Projection * view.View;
		const Frustum frustum = Frustum::FromViewProjection(viewProjection);
		const bool showBounds = HasFlag(view.Shapes, DebugShapes::Bounds);
		BuildDrawList(scene, view, alpha, frustum, showBounds, stats);
		if (Result<void> prepared = PrepareJointPalette(); !prepared)
		{
			return prepared.GetError();
		}

		const float exposure = ExposureFromEV100(post.Tonemap.PreExposureEV100);
		PackedLights lights = PackLights(scene, alpha, exposure, &frustum);
		if (lights.Dropped != 0 && !m_ReportedLightOverflow)
		{
			m_ReportedLightOverflow = true;
			GB_CORE_WARN(
				"Renderer: the scene has more than {} visible lights; {} are left out (reported once)", MaxLights,
				lights.Dropped);
		}
		stats.Lights = static_cast<uint32_t>(lights.Lights.size());
		stats.AntiAliasing = post.AntiAlias;

		Gpu::FrameConstants constants;
		constants.View = view.View;
		constants.Projection = view.Projection;
		constants.ViewProjection = viewProjection;
		constants.CameraPosition = glm::vec4(view.GetPosition(), 1.0f);
		constants.Exposure = exposure;
		constants.Time = static_cast<float>(scene.GetTime(alpha));
		constants.LightCount = stats.Lights;
		constants.WorldFromClip = glm::inverse(viewProjection);
		// The edges are found in the picture: the scene is shaded as for no debug view.
		constants.DebugView =
			static_cast<uint32_t>(post.DebugView == RenderDebugView::Edges ? RenderDebugView::None : post.DebugView);
		constants.DebugEncodeSrgb = TonemapPass::NeedsSrgbEncoding(targetInfo.colorFormats[0]) ? 1u : 0u;

		const ShadowFrame shadows = PlanShadows(scene, view, alpha, lights, post.DebugView);
		for (const ShadowFrame::LightShadow& shadow : shadows.LightShadows)
		{
			lights.Lights[shadow.Light].Shadow = shadow.Shadow;
			lights.Lights[shadow.Light].Spot.z = shadow.Strength;
		}
		stats.ShadowedLocalLights = static_cast<uint32_t>(shadows.Locals.size());
		stats.Cascades = static_cast<uint32_t>(shadows.Cascades.size());
		if (Result<void> prepared = m_ShadowPass->Prepare(shadows.Requirements); !prepared)
		{
			return prepared.GetError();
		}
		if (Result<void> prepared = PrepareMorphs(shadows); !prepared)
		{
			return prepared.GetError();
		}
		const AmbientOcclusionSettings occlusion = BoundedOcclusionSettings(scene.AmbientOcclusion);
		Result<bool> occluded = PrepareOcclusion(**slot, occlusion);
		if (!occluded)
		{
			return occluded.GetError();
		}
		stats.AmbientOcclusion = *occluded;
		(*slot)->Targets.AmbientOcclusion = *occluded ? (*slot)->Post.Occlusion.GetResult() : nullptr;
		constants.AmbientOcclusion = *occluded ? 1u : 0u;
		if (Result<void> bound = BindLighting(**slot); !bound)
		{
			return bound.GetError();
		}
		Result<bool> skybox = PrepareEnvironment(scene, view, exposure, constants);
		if (!skybox)
		{
			return skybox.GetError();
		}

		m_Lines.clear();
		if (view.DrawDebugLines)
		{
			m_Lines = scene.DebugLines;
		}
		m_ShapeLines.Clear();
		for (const AABB& bounds : m_Bounds)
		{
			m_ShapeLines.DrawAABB(bounds, glm::vec4(1.0f, 0.85f, 0.2f, 1.0f));
		}
		AppendDebugShapes(
			scene, view.Shapes, alpha, static_cast<float>(size.x) / static_cast<float>(size.y), m_ShapeLines);
		m_Lines.insert(m_Lines.end(), m_ShapeLines.GetLines().begin(), m_ShapeLines.GetLines().end());
		stats.DebugLines = static_cast<uint32_t>(m_Lines.size());

		Result<uint64_t> triangles = Record(
			view, **slot, post, target, constants, lights.Lights, shadows, occlusion, *skybox, stats.ShadowDraws);
		if (!triangles)
		{
			return triangles.GetError();
		}
		stats.Triangles = *triangles;
		stats.DeformedMeshes = m_MorphPass->Commit();
		// Only now: a frame that failed left the view's exposure as it was.
		(*slot)->Adapting = post.AutoExposure;
		(*slot)->HistoryEpoch = scene.HistoryEpoch;
		(*slot)->ViewHistoryEpoch = view.HistoryEpoch;
		(*slot)->LastFrame = post.Time;
		return stats;
	}

	Result<uint64_t> SceneRenderer::Record(
		const RenderView& view, const TargetSlot& slot, const PostFrame& post, nvrhi::IFramebuffer* target,
		const Gpu::FrameConstants& constants, std::span<const Gpu::Light> lights, const ShadowFrame& shadows,
		const AmbientOcclusionSettings& occlusion, bool skybox, uint32_t& shadowDraws)
	{
		const ViewTargets& targets = slot.Targets;
		nvrhi::IDevice& device = *m_Device.GetNvrhiDevice();
		// The target's color with the view's depth, for the overlays that are depth tested. Made per call: targets
		// such as back buffers must not be kept across frames.
		const nvrhi::FramebufferHandle overlay =
			device.createFramebuffer(nvrhi::FramebufferDesc()
		                                 .addColorAttachment(target->getDesc().colorAttachments[0])
		                                 .setDepthAttachment(targets.Depth));
		if (!overlay)
		{
			return Error("NVRHI could not create the overlay framebuffer (see the log)");
		}
		const nvrhi::FramebufferHandle colorOnly = device.createFramebuffer(
			nvrhi::FramebufferDesc().addColorAttachment(target->getDesc().colorAttachments[0]));
		if (!colorOnly)
		{
			return Error("NVRHI could not create the debug view framebuffer (see the log)");
		}

		nvrhi::ICommandList& commandList = *m_CommandList;
		commandList.open();
		const auto record = [&]() -> Result<uint64_t> {
			commandList.writeBuffer(m_FrameConstants, &constants, sizeof(constants));
			if (!lights.empty())
			{
				commandList.writeBuffer(m_LightBuffer, lights.data(), lights.size_bytes());
			}
			if (!m_Palette.empty())
			{
				commandList.writeBuffer(m_JointBuffer, m_Palette.data(), m_Palette.size() * sizeof(glm::mat4));
			}
			commandList.writeBuffer(m_ShadowConstants, &shadows.Constants, sizeof(shadows.Constants));
			if (!shadows.Slices.empty())
			{
				commandList.writeBuffer(
					m_ShadowSlices, shadows.Slices.data(), shadows.Slices.size() * sizeof(Gpu::ShadowSlice));
			}
			// Before every pass that draws: they all read the deformed streams.
			if (Result<void> deformed = m_MorphPass->Record(commandList); !deformed)
			{
				return deformed.GetError();
			}
			Result<uint32_t> shadowCalls = m_ShadowPass->Execute(commandList, shadows.Maps, m_Casters);
			if (!shadowCalls)
			{
				return shadowCalls.GetError();
			}
			shadowDraws = *shadowCalls;
			const SceneFrame frame{ commandList, targets, m_Draws, m_FrameBindingSet, slot.Post.LightingBindings };
			if (Result<uint64_t> depth = m_DepthPrepass->Execute(frame); !depth)
			{
				return depth.GetError();
			}
			if (constants.AmbientOcclusion != 0)
			{
				if (Result<void> computed =
				        m_OcclusionPass->Execute(commandList, slot.Post.Occlusion, occlusion, view.Projection);
				    !computed)
				{
					return computed.GetError();
				}
			}
			Result<uint64_t> opaque = m_ForwardPass->ExecuteOpaque(frame);
			if (!opaque)
			{
				return opaque.GetError();
			}
			if (skybox)
			{
				if (Result<void> sky = m_SkyboxPass->Execute(frame); !sky)
				{
					return sky.GetError();
				}
			}
			Result<uint64_t> transparent = m_ForwardPass->ExecuteTransparent(frame);
			if (!transparent)
			{
				return transparent.GetError();
			}
			// Exposed with exactly what the scene was pre-exposed with, unless adapting carries it over. A new
			// adaptation starts there too (an all black picture says nothing).
			if (!post.AutoExposure || post.Restart)
			{
				commandList.writeBuffer(slot.Exposure, &post.Tonemap.PreExposureEV100, sizeof(float));
			}
			if (post.AutoExposure)
			{
				const AutoExposureSettings adaptation{ post.Tonemap.PreExposureEV100, post.MinEV100, post.MaxEV100,
					                                   post.Blend };
				if (Result<void> adapted =
				        m_AutoExposurePass->Execute(commandList, slot.Post.ExposureBindings, targets.Size, adaptation);
				    !adapted)
				{
					return adapted.GetError();
				}
			}
			// The skybox covers everything already.
			if (!skybox)
			{
				if (Result<void> background = m_BackgroundPass->Execute(
						commandList, slot.Post.BackgroundBindings, glm::vec3(view.ClearColor),
						post.Tonemap.PreExposureEV100, post.Tonemap.ExposureCompensation,
						targets.SceneColorFramebuffer);
				    !background)
				{
					return background.GetError();
				}
			}
			if (post.Tonemap.BloomIntensity > 0.0f)
			{
				if (Result<void> bloomed =
				        m_BloomPass->Execute(commandList, slot.Post.Bloom, post.Tonemap.PreExposureEV100);
				    !bloomed)
				{
					return bloomed.GetError();
				}
			}
			const bool showEdges = post.DebugView == RenderDebugView::Edges;
			if (post.DebugView == RenderDebugView::None || showEdges)
			{
				// Anti-aliasing (and the view of its edges) reads the tonemapped picture from a texture of its own.
				const bool filtered = post.AntiAlias || showEdges;
				nvrhi::IFramebuffer* tonemapTarget = filtered ? slot.Post.Smaa.ColorFramebuffer.Get() : overlay.Get();
				if (Result<void> tonemapped =
				        m_TonemapPass->Execute(commandList, slot.Post.TonemapBindings, post.Tonemap, tonemapTarget);
				    !tonemapped)
				{
					return tonemapped.GetError();
				}
				if (filtered)
				{
					if (Result<void> edges = m_SmaaPass->DetectEdges(commandList, slot.Post.Smaa); !edges)
					{
						return edges.GetError();
					}
					Result<void> written = showEdges ? m_SmaaPass->ShowEdges(commandList, slot.Post.Smaa, colorOnly)
													 : m_SmaaPass->Resolve(commandList, slot.Post.Smaa, colorOnly);
					if (!written)
					{
						return written.GetError();
					}
				}
			}
			// Without the view's depth, which the pass reads instead.
			else if (Result<void> shown = m_DebugViewPass->Execute(
						 commandList, m_FrameBindingSet, slot.Post.DebugViewBindings, slot.Post.LightingBindings,
						 colorOnly);
			         !shown)
			{
				return shown.GetError();
			}
			if (Result<void> lines = m_DebugLinePass->Execute(commandList, m_Lines, constants.ViewProjection, overlay);
			    !lines)
			{
				return lines.GetError();
			}
			return *opaque + *transparent;
		};
		Result<uint64_t> recorded = record();
		commandList.close();
		if (!recorded)
		{
			return recorded.GetError();
		}
		device.executeCommandList(m_CommandList);
		return recorded;
	}
}
