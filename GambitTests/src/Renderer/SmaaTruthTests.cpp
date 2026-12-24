#include "Renderer/RenderFixture.h"
#include "TestUtils/GpuTest.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/Image.h"
#include "Gambit/Renderer/MeshFactory.h"

#include <doctest/doctest.h>

#include <cmath>

// Anti-aliasing measured against the truth: the same picture with 8 x 8 samples per pixel, averaged in linear light.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr uint32_t Width = 128;
	constexpr uint32_t Height = 96;
	constexpr uint32_t Samples = 8;

	// The world's size of a pixel at the origin, for the camera of Truth.
	constexpr float PixelSize = 0.0379f;

	glm::vec3 LinearPixel(const Image& picture, uint32_t x, uint32_t y)
	{
		const glm::vec4 pixel = picture.GetPixel(x, y);
		return { SrgbToLinear(pixel.r), SrgbToLinear(pixel.g), SrgbToLinear(pixel.b) };
	}

	// Renders scenes at both resolutions. Assets are made once for each: their handles agree.
	struct Truth
	{
		GraphicsDevice& Device;
		RenderFixture Fine;
		RenderFixture Coarse;

		explicit Truth(GraphicsDevice& device)
			: Device(device), Fine(device, Width * Samples, Height * Samples), Coarse(device, Width, Height)
		{}

		AssetHandle Add(const MaterialData& material)
		{
			static_cast<void>(Fine.AddMaterial(material));
			return Coarse.AddMaterial(material);
		}

		// A surface that shows `color` as it is.
		AssetHandle Glowing(const glm::vec3& color)
		{
			MaterialData material;
			material.BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
			material.EmissiveColor = color;
			material.EmissiveStrength = 1.2f; // what EV 0 exposes to 1
			return Add(material);
		}

		AssetHandle Textured(const Image& image)
		{
			MaterialData material;
			material.Roughness = 0.9f;
			material.BaseColorTexture = Fine.AddTexture(image, {});
			REQUIRE(Coarse.AddTexture(image, {}) == material.BaseColorTexture);
			return Add(material);
		}

		// The error that anti-aliasing leaves, as a part of the error without it: root mean squares of the
		// differences to the truth.
		float Compare(RenderScene scene, float background)
		{
			scene.Rendering.Tonemap = Tonemapper::None;
			scene.AmbientOcclusion.Enabled = false; // depends on the resolution
			CameraComponent camera;
			camera.VerticalFOV = 40.0f;
			camera.ClearColor = glm::vec4(glm::vec3(background), 1.0f);
			RenderView view = MakeView({ 0.0f, 0.0f, 5.0f }, glm::vec3(0.0f), camera, Coarse.GetAspectRatio());
			Fine.Render(scene, view);
			const Image fine = ReadBack(Device, Fine.Target);
			Coarse.Render(scene, view);
			const Image none = ReadBack(Device, Coarse.Target);
			view.AntiAliasing = AntiAliasingMode::SMAA;
			CHECK(Coarse.Render(scene, view).AntiAliasing);
			const Image smaa = ReadBack(Device, Coarse.Target);

			float errorNone = 0.0f;
			float errorSmaa = 0.0f;
			for (uint32_t y = 0; y < Height; ++y)
			{
				for (uint32_t x = 0; x < Width; ++x)
				{
					glm::vec3 truth(0.0f);
					for (uint32_t row = 0; row < Samples; ++row)
					{
						for (uint32_t column = 0; column < Samples; ++column)
						{
							truth += LinearPixel(fine, x * Samples + column, y * Samples + row);
						}
					}
					truth /= static_cast<float>(Samples * Samples);
					const glm::vec3 differenceNone = LinearPixel(none, x, y) - truth;
					const glm::vec3 differenceSmaa = LinearPixel(smaa, x, y) - truth;
					errorNone += glm::dot(differenceNone, differenceNone);
					errorSmaa += glm::dot(differenceSmaa, differenceSmaa);
				}
			}
			REQUIRE(errorNone > 0.1f);
			return std::sqrt(errorSmaa / errorNone);
		}
	};

	// Bars through the center, 30 degrees apart.
	RenderScene MakeStar(float thickness, AssetHandle material)
	{
		RenderScene scene;
		for (float degrees = 3.0f; degrees < 180.0f; degrees += 30.0f)
		{
			scene.DrawItems.push_back(MakeDraw(
				MeshFactory::GetHandle(PrimitiveMesh::Quad),
				ComposeTransform(
					glm::vec3(0.0f), glm::angleAxis(glm::radians(degrees), glm::vec3(0.0f, 0.0f, 1.0f)),
					{ 3.4f, thickness, 1.0f }),
				{ material }));
		}
		return scene;
	}

	// The place of one of 12 things beside each other, off the grid of the pixels.
	glm::vec3 Cell(int index)
	{
		const int column = index % 4;
		const int row = index / 4;
		return { -1.71f + 1.153f * static_cast<float>(column), -1.13f + 1.147f * static_cast<float>(row), 0.0f };
	}
}

TEST_CASE("Renderer: anti-aliasing is closer to a supersampled picture than none" * doctest::test_suite("slow"))
{
	GB_GPU_TEST(device);
	Truth truth(device);

	// The bounds lie a little above what was measured (docs/guides/Rendering.md); 1 is no better than none.
	// Thin bars in all directions, bright ones and dark ones. What is brighter than the screen shows looks as white
	// here: tonemapping comes before the filter.
	const AssetHandle white = truth.Glowing(glm::vec3(1.0f));
	const AssetHandle black = truth.Glowing(glm::vec3(0.0f));
	CHECK(truth.Compare(MakeStar(1.0f * PixelSize, white), 0.0f) < 0.65f);
	CHECK(truth.Compare(MakeStar(1.0f * PixelSize, black), 1.0f) < 0.65f);
	CHECK(truth.Compare(MakeStar(2.5f * PixelSize, white), 0.0f) < 0.55f);

	// Quads turned by many angles, in color.
	RenderScene quads;
	const AssetHandle orange = truth.Glowing({ 1.0f, 0.5f, 0.1f });
	for (int index = 0; index < 12; ++index)
	{
		const float degrees = 4.0f + 7.3f * static_cast<float>(index);
		quads.DrawItems.push_back(MakeDraw(
			MeshFactory::GetHandle(PrimitiveMesh::Quad),
			Place(Cell(index), 0.75f, glm::angleAxis(glm::radians(degrees), glm::vec3(0.0f, 0.0f, 1.0f))), { orange }));
	}
	CHECK(truth.Compare(quads, 0.3f) < 0.55f);

	// Curved, shaded surfaces of many sizes: where a curve touches a row of pixels cannot be told from the picture.
	RenderScene spheres;
	for (int index = 0; index < 12; ++index)
	{
		spheres.DrawItems.push_back(MakeDraw(
			MeshFactory::GetHandle(PrimitiveMesh::Sphere),
			Place(Cell(index), 0.5f + 0.047f * static_cast<float>(index))));
	}
	spheres.DirectionalLights.push_back(MakeSun({ -0.4f, -0.7f, -0.6f }, 3.0f));
	CHECK(truth.Compare(spheres, 0.3f) < 0.9f);

	// Textured cubes.
	Image pattern(64, 64, ImageFormat::RGBA8);
	for (uint32_t y = 0; y < 64; ++y)
	{
		for (uint32_t x = 0; x < 64; ++x)
		{
			const float wave = std::sin(static_cast<float>(x) * 0.7f) * std::cos(static_cast<float>(y) * 0.5f);
			const float value = 0.5f + 0.1f * wave;
			pattern.SetPixel(x, y, { value, value * 0.8f, value * 0.6f, 1.0f });
		}
	}
	RenderScene cubes;
	const AssetHandle textured = truth.Textured(pattern);
	for (int index = 0; index < 12; ++index)
	{
		const glm::vec3 degrees(20.0f, 13.0f * static_cast<float>(index), 7.0f * static_cast<float>(index));
		cubes.DrawItems.push_back(MakeDraw(
			MeshFactory::GetHandle(PrimitiveMesh::Cube), Place(Cell(index), 0.55f, glm::quat(glm::radians(degrees))),
			{ textured }));
	}
	cubes.DirectionalLights.push_back(MakeSun({ -0.4f, -0.7f, -0.6f }, 3.0f));
	cubes.Environment = truth.Coarse.AmbientSky(0.3f);
	static_cast<void>(truth.Fine.AmbientSky(0.3f));
	CHECK(truth.Compare(cubes, 0.0f) < 0.75f);
}
