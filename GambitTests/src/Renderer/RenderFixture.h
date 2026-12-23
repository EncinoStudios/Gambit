#pragma once

#include "Renderer/EnvironmentTestSupport.h"
#include "Renderer/RendererTestSupport.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/Renderer/SceneRenderer.h"

#include <doctest/doctest.h>

#include <cmath>
#include <format>
#include <string>
#include <utility>
#include <vector>

// What the tests that render scenes share.

namespace Gambit::Tests
{
	inline nvrhi::TextureHandle
	CreateTarget(GraphicsDevice& device, uint32_t width, uint32_t height, nvrhi::Format format)
	{
		nvrhi::TextureHandle texture =
			device.GetNvrhiDevice()->createTexture(nvrhi::TextureDesc()
		                                               .setWidth(width)
		                                               .setHeight(height)
		                                               .setFormat(format)
		                                               .setIsRenderTarget(true)
		                                               .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                               .setKeepInitialState(true)
		                                               .setDebugName("Test render target"));
		REQUIRE(texture != nullptr);
		return texture;
	}

	inline Image ReadBack(GraphicsDevice& device, nvrhi::ITexture* texture, uint32_t mipLevel = 0)
	{
		Result<Image> image = device.ReadbackTexture(texture, mipLevel);
		const std::string problem = image.HasValue() ? std::string() : image.GetError().Message;
		REQUIRE_MESSAGE(image.HasValue(), problem);
		return std::move(*image);
	}

	// A project, a scene renderer on the shared device and a target to render into.
	struct RenderFixture
	{
		RendererProject Project;
		SceneRenderer Renderer;
		nvrhi::TextureHandle Target;
		nvrhi::FramebufferHandle Framebuffer;
		uint64_t NextHandle = 0x7000;

		RenderFixture(
			GraphicsDevice& device, uint32_t width, uint32_t height, nvrhi::Format format = nvrhi::Format::SRGBA8_UNORM)
			: Renderer(device, Project.Assets), Target(CreateTarget(device, width, height, format))
		{
			Framebuffer =
				device.GetNvrhiDevice()->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(Target));
			REQUIRE(Framebuffer != nullptr);
		}

		[[nodiscard]] float GetAspectRatio() const
		{
			return static_cast<float>(Target->getDesc().width) / static_cast<float>(Target->getDesc().height);
		}

		// A material (or texture) for this test only: a built-in asset with a handle of its own.
		AssetHandle AddMaterial(const MaterialData& data)
		{
			const AssetHandle handle(NextHandle++);
			Project.Assets.RegisterBuiltinAsset(
				handle, AssetType::Material, std::format("Test/{}", handle.ToString()),
				[data] { return Ref<Asset>(CreateRef<Material>(data)); });
			return handle;
		}

		AssetHandle AddTexture(const Image& image, const TextureImportSettings& settings)
		{
			const AssetHandle handle(NextHandle++);
			Project.Assets.RegisterBuiltinAsset(
				handle, AssetType::Texture, std::format("Test/{}", handle.ToString()),
				[image, settings] { return Ref<Asset>(CreateRef<Texture2D>(image, settings)); });
			return handle;
		}

		// A white sky of `luminance` cd/m^2 that lights everything from all directions and is not drawn.
		RenderEnvironment AmbientSky(float luminance)
		{
			const AssetHandle handle(0x6fff);
			if (!Project.Assets.IsBuiltinAsset(handle))
			{
				Project.Assets.RegisterBuiltinAsset(handle, AssetType::Environment, "Test/WhiteSky", [] {
					const Image white = MakeEquirect(8, [](const glm::vec3&) { return glm::vec3(1.0f); });
					Result<Ref<EnvironmentMap>> environment = EnvironmentMap::Create(white, { 16 });
					return environment ? Ref<Asset>(*environment) : Ref<Asset>();
				});
			}
			return { handle, luminance, 0.0f, false, 0.0f };
		}

		SceneRenderStats Render(const RenderScene& scene, const RenderView& view, float alpha = 1.0f)
		{
			Result<SceneRenderStats> stats = Renderer.Render(scene, view, alpha, Framebuffer);
			const std::string problem = stats.HasValue() ? std::string() : stats.GetError().Message;
			REQUIRE_MESSAGE(stats.HasValue(), problem);
			return *stats;
		}
	};

	inline RenderDrawItem
	MakeDraw(AssetHandle mesh, const glm::mat4& transform, std::vector<AssetHandle> overrides = {})
	{
		RenderDrawItem item;
		item.Mesh = mesh;
		item.Transform.Previous = transform;
		item.Transform.Current = transform;
		item.MaterialOverrides = std::move(overrides);
		return item;
	}

	inline glm::mat4
	Place(const glm::vec3& translation, float scale = 1.0f, const glm::quat& rotation = glm::quat(1, 0, 0, 0))
	{
		return ComposeTransform(translation, rotation, glm::vec3(scale));
	}

	// A light (or camera) whose -Z axis points along `direction`.
	inline glm::mat4 Facing(const glm::vec3& position, const glm::vec3& direction)
	{
		const glm::vec3 forward = glm::normalize(direction);
		const glm::vec3 up = std::abs(forward.y) > 0.99f ? glm::vec3(0.0f, 0.0f, -1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
		return glm::inverse(glm::lookAtRH(position, position + forward, up));
	}

	inline RenderView
	MakeView(const glm::vec3& eye, const glm::vec3& target, const CameraComponent& camera, float aspect)
	{
		RenderView view;
		const glm::vec3 forward = glm::normalize(target - eye);
		const glm::vec3 up = std::abs(forward.y) > 0.99f ? glm::vec3(0.0f, 0.0f, -1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
		view.View = glm::lookAtRH(eye, target, up);
		view.Projection = MakeProjection(camera, aspect);
		view.ClearColor = camera.ClearColor;
		view.ExposureEV100 = 0.0f;
		// What these tests are about shows as tonemapping made it (D-134); SmaaRenderTests ask for anti-aliasing.
		view.AntiAliasing = AntiAliasingMode::None;
		return view;
	}

	inline RenderDirectionalLight
	MakeSun(const glm::vec3& direction, float illuminance, const glm::vec3& color = glm::vec3(1))
	{
		RenderDirectionalLight sun;
		sun.Transform.Previous = sun.Transform.Current = Facing(glm::vec3(0.0f), direction);
		sun.Light.Illuminance = illuminance;
		sun.Light.Color = color;
		return sun;
	}
}
