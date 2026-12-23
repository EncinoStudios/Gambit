#pragma once

#include "Renderer/RenderFixture.h"

#include "Gambit/Renderer/MeshFactory.h"

#include <cstdint>

// What the shadow and occlusion tests share: a ground plane seen from straight above, lit by one light, and the
// picture as pre-exposed luminance.

namespace Gambit::Tests
{
	struct GroundScene
	{
		static constexpr uint32_t Pixels = 128;
		static constexpr float Extent = 8.0f; // world units across the picture

		RenderFixture Fixture;
		RenderScene Scene;
		RenderView View;
		AssetHandle White;

		explicit GroundScene(GraphicsDevice& device)
			: Fixture(device, Pixels, Pixels, nvrhi::Format::RGBA16_FLOAT)
		{
			MaterialData white;
			white.BaseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f);
			white.Roughness = 1.0f;
			White = Fixture.AddMaterial(white);
			Scene.Rendering.Tonemap = Tonemapper::None;
			Scene.AmbientOcclusion.Enabled = false;
			CameraComponent camera;
			camera.Projection = ProjectionType::Orthographic;
			camera.OrthoSize = Extent;
			camera.Near = 1.0f;
			camera.Far = 30.0f;
			camera.ClearColor = glm::vec4(0.0f);
			View = MakeView(glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(0.0f), camera, 1.0f);
			Scene.DrawItems.push_back(
				MakeDraw(MeshFactory::GetHandle(PrimitiveMesh::Plane), Place(glm::vec3(0.0f), 40.0f), { White }));
		}

		// Back to the ground alone, without lights. A renderer takes a tenth of a second to make, so cases share one.
		void Clear()
		{
			Scene.DrawItems.resize(1);
			Scene.DirectionalLights.clear();
			Scene.PointLights.clear();
			Scene.SpotLights.clear();
		}

		void Add(PrimitiveMesh mesh, const glm::mat4& transform)
		{
			Scene.DrawItems.push_back(MakeDraw(MeshFactory::GetHandle(mesh), transform, { White }));
		}

		// The sun travels along `direction`; it lights a surface facing it with 2 lux (exposed at EV100 0).
		void AddSun(const glm::vec3& direction) { Scene.DirectionalLights.push_back(MakeSun(direction, 2.0f)); }

		Image Render()
		{
			Fixture.Render(Scene, View);
			return ReadBack(Fixture.Renderer.GetDevice(), Fixture.Target);
		}

		// The same picture without any shadow.
		Image RenderUnshadowed()
		{
			const bool enabled = Scene.Shadows.Enabled;
			Scene.Shadows.Enabled = false;
			const Image image = Render();
			Scene.Shadows.Enabled = enabled;
			return image;
		}

		// The pixel that shows the ground point (x, z): screen right is +x, screen down +z.
		static glm::uvec2 PixelOf(float x, float z)
		{
			const auto pixel = [](float world) {
				return static_cast<uint32_t>((world / Extent + 0.5f) * static_cast<float>(Pixels));
			};
			return { pixel(x), pixel(z) };
		}

		static float ValueAt(const Image& image, float x, float z)
		{
			const glm::uvec2 pixel = PixelOf(x, z);
			return image.GetPixel(pixel.x, pixel.y).g;
		}
	};
}
