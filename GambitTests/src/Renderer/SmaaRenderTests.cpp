#include "Renderer/RenderFixture.h"
#include "TestUtils/Golden.h"
#include "TestUtils/GpuTest.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/RHI/Image.h"
#include "Gambit/Renderer/MeshFactory.h"
#include "Gambit/Renderer/Passes/SmaaPass.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <optional>
#include <tuple>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr std::array ByteFormats = { nvrhi::Format::RGBA8_UNORM, nvrhi::Format::BGRA8_UNORM,
		                                 nvrhi::Format::SRGBA8_UNORM };

	// The anti-aliasing pass on a picture of the test's own.
	struct SmaaFixture
	{
		GraphicsDevice& Device;
		SmaaPass Pass;
		SmaaChain Chain;
		nvrhi::TextureHandle Target;
		nvrhi::FramebufferHandle Framebuffer;

		explicit SmaaFixture(GraphicsDevice& device)
			: Device(device), Pass(device)
		{}

		// `picture` is what tonemapping would have written: for 8-bit formats the encoded bytes, else linear values.
		// Returns the target, after Resolve or ShowEdges.
		Image Run(const Image& picture, nvrhi::Format format, bool edges = false)
		{
			const glm::uvec2 size(picture.GetWidth(), picture.GetHeight());
			if (Chain.Size != size || Chain.TargetFormat != format)
			{
				Result<SmaaChain> chain = Pass.CreateChain(size, format);
				REQUIRE(chain.HasValue());
				Chain = std::move(*chain);
				Target = CreateTarget(Device, size.x, size.y, format);
				Framebuffer =
					Device.GetNvrhiDevice()->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(Target));
				REQUIRE(Framebuffer != nullptr);
			}
			nvrhi::CommandListHandle commandList = Device.GetNvrhiDevice()->createCommandList();
			commandList->open();
			commandList->writeTexture(Chain.Color, 0, 0, picture.GetPixels().data(), picture.GetRowPitch());
			REQUIRE(Pass.DetectEdges(*commandList, Chain).HasValue());
			Result<void> written = edges ? Pass.ShowEdges(*commandList, Chain, Framebuffer)
										 : Pass.Resolve(*commandList, Chain, Framebuffer);
			REQUIRE(written.HasValue());
			commandList->close();
			Device.GetNvrhiDevice()->executeCommandList(commandList);
			return ReadBack(Device, Target);
		}
	};

	using Shade = std::function<glm::vec4(uint32_t x, uint32_t y)>;

	Image Paint(uint32_t width, uint32_t height, const Shade& shade, ImageFormat format = ImageFormat::RGBA8)
	{
		Image image(width, height, format);
		for (uint32_t y = 0; y < height; ++y)
		{
			for (uint32_t x = 0; x < width; ++x)
			{
				image.SetPixel(x, y, shade(x, y));
			}
		}
		return image;
	}

	const glm::vec4 Black(0.0f, 0.0f, 0.0f, 1.0f);
	const glm::vec4 White(1.0f);

	// A half plane: what is above the line y = slope * (x - 16) + about 16.3 of a 32 x 32 picture, or below it.
	struct HalfPlane
	{
		float Slope = 0.0f;
		bool Above = false;

		[[nodiscard]] bool Contains(float x, float y, float height) const
		{
			return (y < Slope * (x - 16.0f) + height) == Above;
		}

		// The part of the pixel that the half plane covers. A staircase of 45 degrees is drawn alike for every line
		// through a band of a pixel; what it covers is then, as the reference's area texture has it, the mean of the
		// two outermost of those lines.
		[[nodiscard]] float Coverage(uint32_t x, uint32_t y) const
		{
			const bool diagonal = std::abs(Slope) == 1.0f;
			constexpr int Samples = 16;
			int inside = 0;
			for (int row = 0; row < Samples; ++row)
			{
				for (int column = 0; column < Samples; ++column)
				{
					const float sampleX = static_cast<float>(x) + (static_cast<float>(column) + 0.5f) / Samples;
					const float sampleY = static_cast<float>(y) + (static_cast<float>(row) + 0.5f) / Samples;
					inside += Contains(sampleX, sampleY, diagonal ? 16.0f : 16.3f) ? 1 : 0;
					inside += Contains(sampleX, sampleY, diagonal ? 17.0f : 16.3f) ? 1 : 0;
				}
			}
			return static_cast<float>(inside) / static_cast<float>(2 * Samples * Samples);
		}

		// Whether a renderer draws the pixel: by its center.
		[[nodiscard]] bool IsInside(uint32_t x, uint32_t y) const
		{
			return Contains(
				static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, std::abs(Slope) == 1.0f ? 16.5f : 16.3f);
		}

		// Sampled at the pixel centers, as a renderer draws it.
		[[nodiscard]] Image Aliased() const
		{
			return Paint(32, 32, [this](uint32_t x, uint32_t y) { return IsInside(x, y) ? White : Black; });
		}
	};

	// The mean difference in linear light between a picture (encoded bytes) and the true coverage, away from the
	// border of the picture, where the pattern of an edge is cut off.
	float CoverageError(const Image& picture, const HalfPlane& plane)
	{
		float error = 0.0f;
		for (uint32_t y = 4; y < 28; ++y)
		{
			for (uint32_t x = 4; x < 28; ++x)
			{
				error += std::abs(SrgbToLinear(picture.GetPixel(x, y).r) - plane.Coverage(x, y));
			}
		}
		return error;
	}

	uint32_t CountIntermediate(const Image& picture)
	{
		uint32_t count = 0;
		for (uint32_t y = 0; y < picture.GetHeight(); ++y)
		{
			for (uint32_t x = 0; x < picture.GetWidth(); ++x)
			{
				const float value = picture.GetPixel(x, y).r;
				count += value > 0.02f && value < 0.98f ? 1 : 0;
			}
		}
		return count;
	}

	// The largest difference of a channel between two pictures of one size, in 8-bit levels.
	int LargestDifference(const Image& a, const Image& b)
	{
		REQUIRE(a.GetWidth() == b.GetWidth());
		REQUIRE(a.GetHeight() == b.GetHeight());
		float largest = 0.0f;
		for (uint32_t y = 0; y < a.GetHeight(); ++y)
		{
			for (uint32_t x = 0; x < a.GetWidth(); ++x)
			{
				const glm::vec4 difference = glm::abs(a.GetPixel(x, y) - b.GetPixel(x, y));
				largest = std::max({ largest, difference.r, difference.g, difference.b, difference.a });
			}
		}
		return static_cast<int>(std::lround(largest * 255.0f));
	}
}

TEST_CASE("Renderer: anti-aliasing leaves what has no edges bit for bit" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	SmaaFixture smaa(device);
	// Every byte value in every channel and alpha: neighbors differ by less than an edge needs.
	const Image ramps = Paint(256, 8, [](uint32_t x, uint32_t y) {
		const float up = static_cast<float>(x) / 255.0f;
		const float down = 1.0f - up;
		return y < 4 ? glm::vec4(up, up, up, down) : glm::vec4(down, up, 0.5f, up);
	});
	// Edges along the axes that cross the whole picture are as sharp as they can be.
	const Image across = Paint(32, 32, [](uint32_t, uint32_t y) { return y < 13 ? White : Black; });
	const Image down = Paint(32, 32, [](uint32_t x, uint32_t) { return x < 13 ? Black : White; });
	for (const nvrhi::Format format : ByteFormats)
	{
		CAPTURE(nvrhi::getFormatInfo(format).name);
		for (const Image* picture : { &ramps, &across, &down })
		{
			CHECK(smaa.Run(*picture, format) == *picture);
		}
	}
	const Image linear = Paint(
		256, 4, [](uint32_t x, uint32_t) { return glm::vec4(static_cast<float>(x) * 0.0001f, 0.2f, 3.5f, 0.5f); },
		ImageFormat::RGBA32F);
	CHECK(smaa.Run(linear, nvrhi::Format::RGBA32_FLOAT) == linear);
}

TEST_CASE("Renderer: anti-aliasing smooths slanted edges of every orientation" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	SmaaFixture smaa(device);
	for (const float slope : { 0.25f, 0.55f, 1.0f, 1.8f, 4.0f })
	{
		for (const bool above : { false, true })
		{
			CAPTURE(slope);
			CAPTURE(above);
			const HalfPlane plane{ slope, above };
			const HalfPlane mirrored{ -slope, above };
			for (const HalfPlane& edge : { plane, mirrored })
			{
				CAPTURE(edge.Slope);
				const Image aliased = edge.Aliased();
				const Image smoothed = smaa.Run(aliased, nvrhi::Format::RGBA8_UNORM);
				CHECK(CountIntermediate(smoothed) >= 8);
				// Much closer to what a pixel covers than the aliased picture. An area texture read upside down
				// takes the color of the wrong side and gets further away.
				const float before = CoverageError(aliased, edge);
				const float after = CoverageError(smoothed, edge);
				CAPTURE(before);
				CAPTURE(after);
				CHECK(after < 0.6f * before);
				// Away from the edge nothing changes.
				for (uint32_t y = 0; y < 32; ++y)
				{
					for (uint32_t x = 0; x < 32; ++x)
					{
						const float coverage = edge.Coverage(x, y);
						const bool far = (y < 30 && edge.Coverage(x, y + 2) == coverage)
							&& (y >= 2 && edge.Coverage(x, y - 2) == coverage)
							&& (x < 30 && edge.Coverage(x + 2, y) == coverage)
							&& (x >= 2 && edge.Coverage(x - 2, y) == coverage);
						if (far)
						{
							CHECK(smoothed.GetPixel(x, y) == aliased.GetPixel(x, y));
						}
					}
				}
			}
			// The sRGB and UNORM paths, which read the picture through different views, agree.
			const Image unorm = smaa.Run(plane.Aliased(), nvrhi::Format::RGBA8_UNORM);
			CHECK(LargestDifference(smaa.Run(plane.Aliased(), nvrhi::Format::SRGBA8_UNORM), unorm) <= 1);
			CHECK(LargestDifference(smaa.Run(plane.Aliased(), nvrhi::Format::BGRA8_UNORM), unorm) == 0);
		}
	}
}

TEST_CASE("Renderer: anti-aliasing blends colors and keeps alpha" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	SmaaFixture smaa(device);
	const HalfPlane plane{ 0.55f, true };
	const Image picture = Paint(32, 32, [&](uint32_t x, uint32_t y) {
		const float alpha = static_cast<float>((x * 37 + y * 91) % 256) / 255.0f;
		return glm::vec4(glm::vec3(plane.IsInside(x, y) ? 1.0f : 0.0f), alpha);
	});
	for (const nvrhi::Format format :
	     { nvrhi::Format::RGBA8_UNORM, nvrhi::Format::SRGBA8_UNORM, nvrhi::Format::RGBA32_FLOAT })
	{
		CAPTURE(nvrhi::getFormatInfo(format).name);
		const bool isFloat = format == nvrhi::Format::RGBA32_FLOAT;
		const Image input = isFloat ? ConvertImage(picture, ImageFormat::RGBA32F, TransferFunction::Linear) : picture;
		const Image smoothed = smaa.Run(input, format);
		CHECK(CountIntermediate(smoothed) >= 8);
		for (uint32_t y = 0; y < 32; ++y)
		{
			for (uint32_t x = 0; x < 32; ++x)
			{
				CHECK(smoothed.GetPixel(x, y).a == input.GetPixel(x, y).a);
			}
		}
	}
}

TEST_CASE("Renderer: anti-aliasing finds edges on encoded values and blends linear light" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	SmaaFixture smaa(device);
	const HalfPlane plane{ 0.25f, true };
	// 0.02 in linear light is below the threshold of 0.1 and 39 of 255 levels, above it, once encoded.
	const Image dim = Paint(
		32, 32,
		[&](uint32_t x, uint32_t y) { return plane.IsInside(x, y) ? glm::vec4(0.02f, 0.02f, 0.02f, 1.0f) : Black; },
		ImageFormat::RGBA32F);
	const Image smoothed = smaa.Run(dim, nvrhi::Format::RGBA32_FLOAT);
	uint32_t between = 0;
	for (uint32_t y = 0; y < 32; ++y)
	{
		for (uint32_t x = 0; x < 32; ++x)
		{
			const float value = smoothed.GetPixel(x, y).r;
			between += value > 0.001f && value < 0.019f ? 1 : 0;
		}
	}
	CHECK(between >= 8);

	// Half a pixel of white is half the light: about 188 of 255 once encoded, not 128.
	const Image blended = smaa.Run(plane.Aliased(), nvrhi::Format::SRGBA8_UNORM);
	const Image aliased = plane.Aliased();
	float light = 0.0f;
	float encoded = 0.0f;
	for (uint32_t x = 4; x < 28; ++x)
	{
		for (uint32_t y = 4; y < 28; ++y)
		{
			light += SrgbToLinear(blended.GetPixel(x, y).r) - SrgbToLinear(aliased.GetPixel(x, y).r);
			encoded += blended.GetPixel(x, y).r - aliased.GetPixel(x, y).r;
		}
	}
	// What one side of the edge gains the other loses in light; the encoded values then gain on the whole.
	CHECK(std::abs(light) < 1.5f);
	CHECK(encoded > 3.0f);
}

TEST_CASE("Renderer: anti-aliasing takes views of any size and keeps no edges" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	SmaaFixture smaa(device);
	for (const glm::uvec2 size : { glm::uvec2(1, 1), glm::uvec2(1, 8), glm::uvec2(7, 1), glm::uvec2(3, 2) })
	{
		CAPTURE(size.x);
		CAPTURE(size.y);
		const Image checker =
			Paint(size.x, size.y, [](uint32_t x, uint32_t y) { return (x + y) % 2 == 0 ? White : Black; });
		const Image smoothed = smaa.Run(checker, nvrhi::Format::RGBA8_UNORM);
		CHECK(smoothed.GetPixel(0, 0).a == 1.0f);
	}
	// A reused chain forgets the edges of the picture before.
	static_cast<void>(smaa.Run(HalfPlane{ 0.55f, true }.Aliased(), nvrhi::Format::RGBA8_UNORM));
	const Image flat = Paint(32, 32, [](uint32_t, uint32_t) { return glm::vec4(0.4f, 0.4f, 0.4f, 1.0f); });
	CHECK(smaa.Run(flat, nvrhi::Format::RGBA8_UNORM) == flat);
	const Image edges = smaa.Run(flat, nvrhi::Format::RGBA8_UNORM, true);
	CHECK(edges == Paint(32, 32, [](uint32_t, uint32_t) { return Black; }));
}

namespace
{
	// A black quad, turned so that its edges slant, before a white background.
	RenderScene MakeSlantedQuad()
	{
		RenderScene scene;
		scene.Rendering.Tonemap = Tonemapper::None;
		const glm::quat turn = glm::angleAxis(glm::radians(20.0f), glm::vec3(0.0f, 0.0f, 1.0f));
		scene.DrawItems.push_back(
			MakeDraw(MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(glm::vec3(0.0f), 1.2f, turn)));
		return scene;
	}

	RenderView MakeQuadView()
	{
		CameraComponent camera;
		camera.ClearColor = glm::vec4(1.0f);
		return MakeView(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f), camera, 1.0f);
	}

	// The picture of a target as 8-bit sRGB values, whatever the target stores.
	Image Displayed(GraphicsDevice& device, const RenderFixture& fixture)
	{
		const Image picture = ReadBack(device, fixture.Target);
		return picture.GetFormat() == ImageFormat::RGBA8
			? picture
			: ConvertImage(picture, ImageFormat::RGBA8, TransferFunction::Srgb);
	}
}

TEST_CASE("Renderer: the view and the scene choose anti-aliasing" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	std::optional<Image> reference;
	for (const nvrhi::Format format : { nvrhi::Format::SRGBA8_UNORM, nvrhi::Format::RGBA8_UNORM,
	                                    nvrhi::Format::BGRA8_UNORM, nvrhi::Format::RGBA16_FLOAT })
	{
		CAPTURE(nvrhi::getFormatInfo(format).name);
		RenderFixture fixture(device, 64, 64, format);
		RenderScene scene = MakeSlantedQuad();
		RenderView view = MakeQuadView();

		view.AntiAliasing = AntiAliasingMode::None;
		CHECK_FALSE(fixture.Render(scene, view).AntiAliasing);
		const Image sharp = ReadBack(device, fixture.Target);
		const Image sharpShown = Displayed(device, fixture);
		CHECK(CountIntermediate(sharpShown) == 0);

		// The view's choice beats the scene's; without one the scene says.
		view.AntiAliasing = AntiAliasingMode::SMAA;
		scene.AntiAliasing = AntiAliasingMode::None;
		CHECK(fixture.Render(scene, view).AntiAliasing);
		const Image smoothed = ReadBack(device, fixture.Target);
		const Image smoothedShown = Displayed(device, fixture);
		CHECK(CountIntermediate(smoothedShown) > 40);
		view.AntiAliasing.reset();
		CHECK_FALSE(fixture.Render(scene, view).AntiAliasing);
		CHECK(ReadBack(device, fixture.Target) == sharp);
		scene.AntiAliasing = AntiAliasingMode::SMAA;
		CHECK(fixture.Render(scene, view).AntiAliasing);
		CHECK(ReadBack(device, fixture.Target) == smoothed);

		// Only pixels along the edges change, and the target stays opaque.
		uint32_t changed = 0;
		for (uint32_t y = 0; y < 64; ++y)
		{
			for (uint32_t x = 0; x < 64; ++x)
			{
				changed += smoothed.GetPixel(x, y) != sharp.GetPixel(x, y) ? 1 : 0;
				CHECK(smoothed.GetPixel(x, y).a == 1.0f);
			}
		}
		CHECK(changed < 300);
		CHECK(smoothed.GetPixel(32, 32) == sharp.GetPixel(32, 32));

		// Every kind of target shows the same picture.
		if (reference)
		{
			CHECK(LargestDifference(*reference, smoothedShown) <= 2);
		}
		reference = smoothedShown;
	}
}

TEST_CASE("Renderer: the edge view shows what anti-aliasing finds" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 64, 64);
	RenderScene scene = MakeSlantedQuad();
	RenderView view = MakeQuadView();
	// Also with anti-aliasing off: the view is asked for.
	view.DebugView = RenderDebugView::Edges;
	CHECK_FALSE(fixture.Render(scene, view).AntiAliasing);
	const Image edges = ReadBack(device, fixture.Target);
	uint32_t left = 0;
	uint32_t top = 0;
	for (uint32_t y = 0; y < 64; ++y)
	{
		for (uint32_t x = 0; x < 64; ++x)
		{
			const glm::vec4 pixel = edges.GetPixel(x, y);
			CHECK((pixel.r == 0.0f || pixel.r == 1.0f));
			CHECK((pixel.g == 0.0f || pixel.g == 1.0f));
			CHECK(pixel.b == 0.0f);
			left += pixel.r == 1.0f ? 1 : 0;
			top += pixel.g == 1.0f ? 1 : 0;
		}
	}
	// The four sides of the quad, of about 20 to 30 pixels each.
	CHECK(left > 30);
	CHECK(top > 30);
	CHECK(edges.GetPixel(32, 32) == glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
	CHECK(edges.GetPixel(1, 1) == glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));

	// Other debug views are not anti-aliased.
	view.DebugView = RenderDebugView::Normals;
	view.AntiAliasing = AntiAliasingMode::None;
	fixture.Render(scene, view);
	const Image normals = ReadBack(device, fixture.Target);
	view.AntiAliasing = AntiAliasingMode::SMAA;
	CHECK_FALSE(fixture.Render(scene, view).AntiAliasing);
	CHECK(ReadBack(device, fixture.Target) == normals);
}

TEST_CASE("Renderer: a view's anti-aliasing follows its size and target" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	const RenderScene scene = MakeSlantedQuad();
	RenderView view = MakeQuadView();
	view.AntiAliasing = AntiAliasingMode::SMAA;
	RenderFixture fixture(device, 64, 64);
	fixture.Render(scene, view);
	const Image first = ReadBack(device, fixture.Target);
	for (const auto& [width, height, format] :
	     { std::tuple{ 32u, 48u, nvrhi::Format::SRGBA8_UNORM }, std::tuple{ 1u, 1u, nvrhi::Format::RGBA8_UNORM },
	       std::tuple{ 64u, 64u, nvrhi::Format::RGBA16_FLOAT } })
	{
		const nvrhi::TextureHandle target = CreateTarget(device, width, height, format);
		const nvrhi::FramebufferHandle framebuffer =
			device.GetNvrhiDevice()->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(target));
		REQUIRE(fixture.Renderer.Render(scene, view, 1.0f, framebuffer).HasValue());
	}
	fixture.Render(scene, view);
	CHECK(ReadBack(device, fixture.Target) == first);
}

TEST_CASE("Renderer: views with their own anti-aliasing share a renderer, at any size" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	const RenderScene scene = MakeSlantedQuad();
	RenderFixture fixture(device, 64, 64);
	const auto render = [&](SceneRenderer& renderer, uint64_t viewId, AntiAliasingMode mode, uint32_t size) {
		const nvrhi::TextureHandle target = CreateTarget(device, size, size, nvrhi::Format::SRGBA8_UNORM);
		const nvrhi::FramebufferHandle framebuffer =
			device.GetNvrhiDevice()->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(target));
		RenderView view = MakeQuadView();
		view.ViewId = viewId;
		view.AntiAliasing = mode;
		REQUIRE(renderer.Render(scene, view, 1.0f, framebuffer).HasValue());
		return ReadBack(device, target);
	};
	// A window that is dragged gives every frame a size of its own; the other view stays as it is.
	const Image still = render(fixture.Renderer, 1, AntiAliasingMode::SMAA, 64);
	for (const uint32_t size : { 65u, 1u, 127u, 33u })
	{
		CAPTURE(size);
		RenderFixture fresh(device, 1, 1);
		CHECK(
			render(fixture.Renderer, 2, AntiAliasingMode::None, size)
			== render(fresh.Renderer, 1, AntiAliasingMode::None, size));
		CHECK(
			render(fixture.Renderer, 2, AntiAliasingMode::SMAA, size)
			== render(fresh.Renderer, 1, AntiAliasingMode::SMAA, size));
		CHECK(render(fixture.Renderer, 1, AntiAliasingMode::SMAA, 64) == still);
	}
}

TEST_CASE("Renderer: anti-aliasing matches its golden images" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 192, 128);
	// Silhouettes and shading edges of many slopes: turned cubes, a sphere and a thin bar before a sky.
	RenderScene scene;
	const auto add = [&](PrimitiveMesh mesh, const glm::vec3& position, const glm::vec3& degrees,
	                     const glm::vec3& scale, const glm::vec3& color) {
		MaterialData material;
		material.BaseColor = glm::vec4(color, 1.0f);
		material.Roughness = 0.8f;
		scene.DrawItems.push_back(MakeDraw(
			MeshFactory::GetHandle(mesh), ComposeTransform(position, glm::quat(glm::radians(degrees)), scale),
			{ fixture.AddMaterial(material) }));
	};
	add(PrimitiveMesh::Cube, { -1.3f, 0.2f, 0.0f }, { 20.0f, 30.0f, 8.0f }, glm::vec3(1.1f), { 0.8f, 0.1f, 0.1f });
	add(PrimitiveMesh::Sphere, { 0.3f, -0.2f, 0.2f }, glm::vec3(0.0f), glm::vec3(1.2f), { 0.9f, 0.9f, 0.9f });
	add(PrimitiveMesh::Cube, { 1.5f, 0.3f, -0.3f }, { 0.0f, 45.0f, 45.0f }, glm::vec3(0.8f), { 0.05f, 0.05f, 0.05f });
	add(PrimitiveMesh::Cube, { 0.0f, 0.9f, 0.3f }, { 0.0f, 0.0f, -7.0f }, { 3.6f, 0.05f, 0.05f },
	    { 0.02f, 0.02f, 0.02f });
	scene.DirectionalLights.push_back(MakeSun({ -0.4f, -0.7f, -0.6f }, 3.0f));

	CameraComponent camera;
	camera.VerticalFOV = 40.0f;
	camera.ClearColor = glm::vec4(0.35f, 0.55f, 0.8f, 1.0f);
	RenderView view = MakeView({ 0.0f, 0.3f, 4.5f }, glm::vec3(0.0f), camera, fixture.GetAspectRatio());

	fixture.Render(scene, view);
	CheckGoldenTexture(device, fixture.Target, "RendererSmaaOff");
	view.AntiAliasing = AntiAliasingMode::SMAA;
	fixture.Render(scene, view);
	CheckGoldenTexture(device, fixture.Target, "RendererSmaaOn");
	view.DebugView = RenderDebugView::Edges;
	fixture.Render(scene, view);
	CheckGoldenTexture(device, fixture.Target, "RendererSmaaEdges");
}
