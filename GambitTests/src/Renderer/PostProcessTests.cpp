#include <doctest/doctest.h>

#include "Renderer/RenderFixture.h"
#include "TestUtils/Golden.h"
#include "TestUtils/GpuTest.h"

#include "Gambit/Renderer/EnvironmentMap.h"
#include "Gambit/Renderer/MeshFactory.h"
#include "Gambit/Renderer/Passes/TonemapPass.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <utility>
#include <vector>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// The output pass run on an HDR image of our own, exposed with exactly what it was pre-exposed with.
	Image Tonemap(GraphicsDevice& device, const Image& hdr, const TonemapSettings& settings)
	{
		nvrhi::IDevice& nvrhiDevice = *device.GetNvrhiDevice();
		const nvrhi::TextureHandle source =
			nvrhiDevice.createTexture(nvrhi::TextureDesc()
		                                  .setWidth(hdr.GetWidth())
		                                  .setHeight(hdr.GetHeight())
		                                  .setFormat(nvrhi::Format::RGBA16_FLOAT)
		                                  .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                  .setKeepInitialState(true)
		                                  .setDebugName("Test HDR"));
		const nvrhi::TextureHandle target =
			CreateTarget(device, hdr.GetWidth(), hdr.GetHeight(), nvrhi::Format::RGBA16_FLOAT);
		const nvrhi::BufferHandle exposure =
			nvrhiDevice.createBuffer(nvrhi::BufferDesc()
		                                 .setByteSize(sizeof(float))
		                                 .setStructStride(sizeof(float))
		                                 .setInitialState(nvrhi::ResourceStates::ShaderResource)
		                                 .setKeepInitialState(true)
		                                 .setDebugName("Test exposure"));
		REQUIRE((source != nullptr && exposure != nullptr));
		const nvrhi::FramebufferHandle framebuffer =
			nvrhiDevice.createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(target));
		TonemapPass pass(device);
		const Result<nvrhi::BindingSetHandle> bindings = pass.CreateBindings(source, source, exposure);
		REQUIRE(bindings.HasValue());

		const nvrhi::CommandListHandle commandList = nvrhiDevice.createCommandList();
		commandList->open();
		const Image half = ConvertImage(hdr, ImageFormat::RGBA16F);
		commandList->writeTexture(source, 0, 0, half.GetPixels().data(), half.GetRowPitch());
		commandList->writeBuffer(exposure, &settings.PreExposureEV100, sizeof(float));
		REQUIRE(pass.Execute(*commandList, *bindings, settings, framebuffer).HasValue());
		commandList->close();
		nvrhiDevice.executeCommandList(commandList);
		return ReadBack(device, target);
	}

	glm::vec3 TonemapOne(GraphicsDevice& device, const glm::vec3& color, const TonemapSettings& settings)
	{
		Image image(1, 1, ImageFormat::RGBA32F);
		image.SetPixel(0, 0, glm::vec4(color, 1.0f));
		return glm::vec3(Tonemap(device, image, settings).GetPixel(0, 0));
	}

	TonemapSettings With(Tonemapper op)
	{
		TonemapSettings settings;
		settings.Operator = op;
		return settings;
	}

	// A view looking straight at a surface that fills it and glows with `luminance` cd/m^2.
	struct GlowingWall
	{
		RenderFixture Fixture;
		RenderScene Scene;
		RenderView View;

		explicit GlowingWall(GraphicsDevice& device)
			: Fixture(device, 64, 64, nvrhi::Format::RGBA16_FLOAT)
		{
			CameraComponent camera;
			camera.ClearColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
			View = MakeView(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f), camera, 1.0f);
			Scene.Rendering.Tonemap = Tonemapper::None;
			View.Post.emplace();
			View.Post->Exposure = ExposureMode::Auto;
			View.Post->BloomIntensity = 0.0f;
			View.Post->AdaptationSpeed = 2.0f;
			View.DeltaTime = 0.5f;
		}

		void Glow(float luminance)
		{
			MaterialData material;
			material.BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
			material.EmissiveColor = glm::vec3(1.0f);
			material.EmissiveStrength = luminance;
			Scene.DrawItems = { MakeDraw(
				MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(glm::vec3(0.0f), 20.0f),
				{ Fixture.AddMaterial(material) }) };
		}

		// Renders a frame and returns the EV100 it was shown with.
		float Frame()
		{
			Fixture.Render(Scene, View);
			const Result<float> ev = Fixture.Renderer.ReadExposureEV100(View.ViewId);
			REQUIRE(ev.HasValue());
			return *ev;
		}

		float Shown() { return ReadBack(Fixture.Renderer.GetDevice(), Fixture.Target).GetPixel(32, 32).r; }
	};
}

TEST_CASE("Renderer: the tone curves have their defining values" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	const auto grey = [&](Tonemapper op, float value) {
		const glm::vec3 out = TonemapOne(device, glm::vec3(value), With(op));
		CHECK(out.r == doctest::Approx(out.g).epsilon(0.01));
		CHECK(out.r == doctest::Approx(out.b).epsilon(0.01));
		return out.r;
	};
	CHECK(grey(Tonemapper::None, 0.25f) == doctest::Approx(0.25f));
	CHECK(grey(Tonemapper::None, 4.0f) == 1.0f);
	CHECK(grey(Tonemapper::Reinhard, 1.0f) == doctest::Approx(0.5f).epsilon(0.002));
	CHECK(grey(Tonemapper::Reinhard, 3.0f) == doctest::Approx(0.75f).epsilon(0.002));
	// Narkowicz's curve at 1: (2.51 + 0.03) / (2.43 + 0.59 + 0.14).
	CHECK(grey(Tonemapper::ACES, 1.0f) == doctest::Approx(2.54f / 3.16f).epsilon(0.002));
	// Neutral keeps mid tones but for its 0.04 black offset, and approaches (never passes) 1.
	CHECK(grey(Tonemapper::KhronosPBRNeutral, 0.5f) == doctest::Approx(0.46f).epsilon(0.002));
	CHECK(grey(Tonemapper::KhronosPBRNeutral, 100.0f) > 0.99f);
	CHECK(grey(Tonemapper::KhronosPBRNeutral, 100.0f) <= 1.0f);
	const glm::vec3 red =
		TonemapOne(device, { 0.6f, 0.2f, 0.1f }, With(Tonemapper::KhronosPBRNeutral)); // below the compression
	CHECK(glm::distance(red, glm::vec3(0.56f, 0.16f, 0.06f)) < 0.002f);
	// AgX: black stays black, middle grey stays near itself, bright values compress towards white, monotonically.
	CHECK(grey(Tonemapper::AgX, 0.0f) < 0.001f);
	CHECK(grey(Tonemapper::AgX, 0.18f) == doctest::Approx(0.215f).epsilon(0.03));
	float previous = 0.0f;
	for (const float value : { 0.01f, 0.1f, 1.0f, 4.0f, 16.0f, 64.0f })
	{
		const float shown = grey(Tonemapper::AgX, value);
		CHECK(shown > previous);
		CHECK(shown <= 1.0f);
		previous = shown;
	}
	// A NaN or an infinity comes out black, whatever the curve.
	CHECK(TonemapOne(device, glm::vec3(std::numeric_limits<float>::quiet_NaN()), With(Tonemapper::ACES)).r == 0.0f);
}

TEST_CASE("Renderer: exposure compensation and grading" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	TonemapSettings settings = With(Tonemapper::None);
	const glm::vec3 color(0.4f, 0.2f, 0.1f);
	const float luminance = glm::dot(color, glm::vec3(0.2126f, 0.7152f, 0.0722f));

	settings.ExposureCompensation = 1.0f;
	CHECK(glm::distance(TonemapOne(device, color, settings), color * 2.0f) < 0.002f);
	settings = With(Tonemapper::None);
	settings.Saturation = 0.0f;
	CHECK(glm::distance(TonemapOne(device, color, settings), glm::vec3(luminance)) < 0.002f);
	settings = With(Tonemapper::None);
	settings.Contrast = 2.0f; // around middle grey: 0.18 stays, twice as bright becomes four times
	CHECK(TonemapOne(device, glm::vec3(0.18f), settings).r == doctest::Approx(0.18f).epsilon(0.005));
	CHECK(TonemapOne(device, glm::vec3(0.36f), settings).r == doctest::Approx(0.72f).epsilon(0.005));
	settings = With(Tonemapper::None);
	settings.Temperature = 1.0f;
	const glm::vec3 warm = TonemapOne(device, glm::vec3(0.4f), settings);
	CHECK(warm.r > warm.g);
	CHECK(warm.g > warm.b);
	CHECK(glm::dot(warm, glm::vec3(0.2126f, 0.7152f, 0.0722f)) == doctest::Approx(0.4f).epsilon(0.1));
	settings = With(Tonemapper::None);
	settings.Tint = 1.0f;
	const glm::vec3 magenta = TonemapOne(device, glm::vec3(0.4f), settings);
	CHECK(magenta.g < magenta.r);
	CHECK(magenta.r == doctest::Approx(magenta.b));
}

TEST_CASE("Renderer: each tonemapper on an HDR ramp matches its golden image" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	// Rows of grey, red, green, blue and orange from 1/64 to 64 times white, logarithmically.
	const std::array<glm::vec3, 5> rows = { glm::vec3(1.0f), glm::vec3(1.0f, 0.05f, 0.05f),
		                                    glm::vec3(0.05f, 1.0f, 0.05f), glm::vec3(0.05f, 0.05f, 1.0f),
		                                    glm::vec3(1.0f, 0.5f, 0.1f) };
	constexpr uint32_t Width = 192;
	constexpr uint32_t RowHeight = 12;
	Image ramp(Width, RowHeight * static_cast<uint32_t>(rows.size()), ImageFormat::RGBA32F);
	for (uint32_t y = 0; y < ramp.GetHeight(); ++y)
	{
		for (uint32_t x = 0; x < Width; ++x)
		{
			const float stops = 12.0f * static_cast<float>(x) / static_cast<float>(Width - 1) - 6.0f;
			ramp.SetPixel(x, y, glm::vec4(rows[y / RowHeight] * std::exp2(stops), 1.0f));
		}
	}
	for (const auto& [op, name] : { std::pair(Tonemapper::ACES, "ACES"), std::pair(Tonemapper::AgX, "AgX"),
	                                std::pair(Tonemapper::KhronosPBRNeutral, "KhronosPBRNeutral"),
	                                std::pair(Tonemapper::Reinhard, "Reinhard"), std::pair(Tonemapper::None, "None") })
	{
		CheckGolden(
			std::format("Tonemapper{}", name),
			ConvertImage(Tonemap(device, ramp, With(op)), ImageFormat::RGBA8, TransferFunction::Srgb));
	}
}

TEST_CASE("Renderer: bloom spreads bright light without changing a uniform picture" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GlowingWall wall(device);
	wall.View.Post->Exposure = ExposureMode::Project;
	wall.View.Post->BloomIntensity = 1.0f; // the picture is the bloom alone
	wall.View.ExposureEV100 = 0.0f;
	wall.Glow(0.6f); // exposed: 0.5
	wall.Frame();
	const Image uniform = ReadBack(device, wall.Fixture.Target);
	for (const glm::uvec2 texel : { glm::uvec2(0, 0), glm::uvec2(32, 32), glm::uvec2(63, 40) })
	{
		CHECK(uniform.GetPixel(texel.x, texel.y).r == doctest::Approx(0.5f).epsilon(0.005));
	}
}

TEST_CASE("Renderer: a bright emissive sphere blooms" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 192, 128);
	MaterialData material;
	material.BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
	material.EmissiveColor = glm::vec3(1.0f, 0.45f, 0.1f);
	material.EmissiveStrength = 30.0f;
	RenderScene scene;
	scene.DrawItems = { MakeDraw(
		MeshFactory::GetHandle(PrimitiveMesh::Sphere), Place(glm::vec3(0.0f), 0.8f),
		{ fixture.AddMaterial(material) }) };
	CameraComponent camera;
	camera.VerticalFOV = 40.0f;
	camera.ClearColor = glm::vec4(0.01f, 0.01f, 0.012f, 1.0f);
	RenderView view = MakeView(glm::vec3(0.0f, 0.0f, 4.0f), glm::vec3(0.0f), camera, fixture.GetAspectRatio());
	fixture.Render(scene, view);
	const Image sharp = ReadBack(device, fixture.Target);
	view.Post.emplace();
	view.Post->BloomIntensity = 0.1f;
	fixture.Render(scene, view);
	const Image bloomed = ReadBack(device, fixture.Target);
	// Around the sphere the glow adds light, falling off with the distance.
	const auto red = [](const Image& image, uint32_t x) { return image.GetPixel(x, 64).r; };
	CHECK(red(bloomed, 132) > red(sharp, 132) + 0.1f);
	CHECK(red(bloomed, 132) > red(bloomed, 160));
	CHECK(red(bloomed, 160) > red(bloomed, 191));
	CHECK(red(bloomed, 160) > red(sharp, 160));
	CheckGoldenTexture(device, fixture.Target, "RendererBloom");
}

TEST_CASE("Renderer: manual exposure replaces the view's" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GlowingWall wall(device);
	wall.Glow(1000.0f);
	wall.View.Post->Exposure = ExposureMode::Manual;
	wall.View.Post->ExposureEV100 = 10.0f;
	CHECK(wall.Frame() == 10.0f);
	CHECK(wall.Shown() == doctest::Approx(1000.0f / (1.2f * 1024.0f)).epsilon(0.005));
}

TEST_CASE(
	"Renderer: auto exposure shows the mean luminance as middle grey and adapts over time" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GlowingWall wall(device);
	// The exposure value of a luminance L at ISO 100 with the meter constant 12.5 is log2(8 L); the histogram's bins
	// are 0.16 stops wide.
	wall.Glow(2000.0f);
	const float bright = wall.Frame();
	CHECK(std::abs(bright - std::log2(8.0f * 2000.0f)) < 0.1f);
	// The frame is shown with it: L / (1.2 * 2^EV) = 1 / 9.6.
	CHECK(wall.Shown() == doctest::Approx(1.0f / 9.6f).epsilon(0.08));

	// Darker now: the exposure covers 1 - e^(-speed * seconds) of the way each frame.
	wall.Glow(5.0f);
	const float dim = std::log2(8.0f * 5.0f);
	const float first = wall.Frame();
	CHECK(std::abs(first - (dim + (bright - dim) * std::exp(-1.0f))) < 0.1f);
	const float second = wall.Frame();
	CHECK(std::abs(second - (dim + (bright - dim) * std::exp(-2.0f))) < 0.1f);

	// A cut, and a reset of the scene's history, adapt at once.
	wall.View.ResetHistory = true;
	CHECK(std::abs(wall.Frame() - dim) < 0.1f);
	wall.View.ResetHistory = false;
	wall.Glow(2000.0f);
	wall.Scene.HistoryEpoch += 1;
	CHECK(std::abs(wall.Frame() - bright) < 0.1f);
	wall.Glow(5.0f);
	wall.View.HistoryEpoch += 1; // the camera was teleported
	CHECK(std::abs(wall.Frame() - dim) < 0.1f);
	wall.Glow(2000.0f);

	// The range bounds it, compensation brightens what is shown without moving the measured exposure.
	wall.View.Post->AutoMaxEV100 = 12.0f;
	wall.View.ResetHistory = true;
	CHECK(wall.Frame() == 12.0f);
	wall.View.Post->AutoMaxEV100 = 20.0f;
	wall.View.Post->ExposureCompensation = 1.0f;
	CHECK(std::abs(wall.Frame() - bright) < 0.1f);
	CHECK(wall.Shown() == doctest::Approx(2.0f / 9.6f).epsilon(0.08));
}

TEST_CASE("Renderer: auto exposure ignores black and the few brightest pixels" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GlowingWall wall(device);
	wall.View.ResetHistory = true;
	// Black around a wall that covers part of the view, and a small spot a thousand times brighter.
	wall.Glow(100.0f);
	wall.Scene.DrawItems[0].Transform.Previous = wall.Scene.DrawItems[0].Transform.Current =
		Place(glm::vec3(0.0f), 1.5f);
	const float alone = wall.Frame();
	CHECK(std::abs(alone - std::log2(800.0f)) < 0.1f);
	MaterialData spot;
	spot.BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
	spot.EmissiveColor = glm::vec3(1.0f);
	spot.EmissiveStrength = 100000.0f;
	wall.Scene.DrawItems.push_back(MakeDraw(
		MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(glm::vec3(0.0f, 0.0f, 0.1f), 0.1f),
		{ wall.Fixture.AddMaterial(spot) }));
	CHECK(std::abs(wall.Frame() - alone) < 0.1f);

	// A black picture says nothing: a new adaptation starts where it was pre-exposed.
	wall.Scene.DrawItems.clear();
	CHECK(wall.Frame() == 10.0f);
}

TEST_CASE("Renderer: the post chain renders views of a single texel" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 1, 1, nvrhi::Format::RGBA16_FLOAT);
	RenderScene scene;
	scene.Rendering.Tonemap = Tonemapper::None;
	RenderView view = MakeView(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f), CameraComponent{}, 1.0f);
	view.ClearColor = glm::vec4(0.25f, 0.25f, 0.25f, 1.0f);
	view.Post.emplace();
	view.Post->BloomIntensity = 0.5f;
	fixture.Render(scene, view);
	CHECK(ReadBack(device, fixture.Target).GetPixel(0, 0).r == doctest::Approx(0.25f).epsilon(0.005));
}

TEST_CASE("Renderer: the post chain keeps infinite and the brightest pixels bright" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	// Infinity can still come from blending; it is the brightest light, not a black hole. NaN is black.
	const float infinity = std::numeric_limits<float>::infinity();
	CHECK(TonemapOne(device, glm::vec3(infinity), With(Tonemapper::ACES)) == glm::vec3(1.0f));
	for (const Tonemapper op :
	     { Tonemapper::ACES, Tonemapper::AgX, Tonemapper::KhronosPBRNeutral, Tonemapper::Reinhard, Tonemapper::None })
	{
		CAPTURE(static_cast<int>(op));
		TonemapSettings extreme = With(op);
		extreme.Contrast = 2.0f;
		extreme.Saturation = 2.0f;
		extreme.ExposureCompensation = 16.0f;
		const glm::vec3 white = TonemapOne(device, glm::vec3(65504.0f), extreme);
		CHECK(white.r == doctest::Approx(1.0f).epsilon(0.01));
		CHECK(TonemapOne(device, glm::vec3(infinity), extreme) == white);
		CHECK(TonemapOne(device, glm::vec3(std::numeric_limits<float>::quiet_NaN()), extreme).r < 0.01f);
		// Without contrast everything is middle grey, black included.
		TonemapSettings flat = With(op);
		flat.Contrast = 0.0f;
		CHECK(TonemapOne(device, glm::vec3(0.0f), flat) == TonemapOne(device, glm::vec3(1.0f), flat));
	}

	// The levels of the bloom chain add up to no more than a half float holds.
	RenderFixture fixture(device, 256, 256, nvrhi::Format::RGBA16_FLOAT);
	RenderScene scene;
	scene.Rendering.Tonemap = Tonemapper::None;
	RenderView view = MakeView(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f), CameraComponent{}, 1.0f);
	MaterialData glow;
	glow.BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
	glow.EmissiveColor = glm::vec3(1.0f);
	glow.EmissiveStrength = 60000.0f * 1.2f; // 60000 once pre-exposed at EV100 0
	scene.DrawItems = { MakeDraw(
		MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(glm::vec3(0.0f), 20.0f), { fixture.AddMaterial(glow) }) };
	view.Post.emplace();
	view.Post->BloomIntensity = 1.0f;
	view.Post->ExposureCompensation = -16.0f;
	fixture.Render(scene, view);
	CHECK(ReadBack(device, fixture.Target).GetPixel(128, 128).r == doctest::Approx(60000.0f / 65536.0f).epsilon(0.01));
}

TEST_CASE("Renderer: settings that are no numbers or out of range render a sane picture" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 16, 16, nvrhi::Format::RGBA16_FLOAT);
	MaterialData grey;
	grey.BaseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);
	const RenderDrawItem wall = MakeDraw(
		MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(glm::vec3(0.0f), 20.0f), { fixture.AddMaterial(grey) });
	uint64_t nextView = 1;
	const auto render = [&](RenderScene scene, RenderView view) {
		scene.DrawItems = { wall };
		view.ViewId = nextView++; // nothing carries over from the last one
		fixture.Render(scene, view);
		fixture.Render(scene, view); // the second frame adapts from the first
		return glm::vec3(ReadBack(device, fixture.Target).GetPixel(8, 8));
	};
	RenderScene scene;
	scene.Rendering.Tonemap = Tonemapper::None;
	scene.Shadows.Enabled = false;
	scene.Environment = { EnvironmentMap::SkyHandle };
	scene.DirectionalLights.push_back(MakeSun({ 0.0f, 0.0f, -1.0f }, 50000.0f));
	RenderView view = MakeView(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f), CameraComponent{}, 1.0f);
	view.ExposureEV100 = 15.0f;
	view.DeltaTime = 0.1f;
	view.Post.emplace();
	const glm::vec3 expected = render(scene, view);
	CHECK(expected.r > 0.05f);

	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float infinity = std::numeric_limits<float>::infinity();
	for (const float broken : { nan, infinity, -infinity })
	{
		CAPTURE(broken);
		// What is not a number counts as the default.
		RenderView bad = view;
		bad.ExposureEV100 = broken;
		bad.Post->ExposureCompensation = broken;
		bad.Post->BloomIntensity = broken;
		bad.Post->Contrast = broken;
		bad.Post->Saturation = broken;
		bad.Post->Temperature = broken;
		bad.Post->Tint = broken;
		CHECK(glm::distance(render(scene, bad), expected) < 0.01f);
		bad.Post->Exposure = ExposureMode::Auto;
		bad.Post->AutoMinEV100 = broken;
		bad.Post->AutoMaxEV100 = broken;
		bad.Post->AdaptationSpeed = broken;
		bad.DeltaTime = broken;
		const glm::vec3 adapted = render(scene, bad);
		CHECK(adapted.g > 0.05f);
		CHECK(adapted.g < 0.3f);

		// A broken light or environment lights nothing; the others still do.
		RenderScene lights = scene;
		RenderDirectionalLight second = MakeSun({ 0.0f, 0.0f, -1.0f }, broken);
		lights.DirectionalLights.push_back(second);
		lights.Environment.Rotation = broken;
		lights.Environment.SkyboxBlur = broken;
		CHECK(render(lights, view).r == doctest::Approx(expected.r).epsilon(0.02));
		lights.Environment.Intensity = broken;
		const float sunOnly = render(lights, view).r;
		CHECK(sunOnly > 0.0f);
		CHECK(sunOnly < expected.r);
	}
	// Extreme numbers are clamped to the range of the fields.
	const float huge = std::numeric_limits<float>::max();
	for (const float extreme : { huge, -huge })
	{
		CAPTURE(extreme);
		RenderView bad = view;
		bad.Post->Contrast = extreme;
		bad.Post->Saturation = extreme;
		bad.Post->Temperature = extreme;
		bad.Post->Tint = extreme;
		bad.Post->BloomIntensity = extreme;
		bad.Post->ExposureCompensation = extreme;
		RenderScene bright = scene;
		bright.DirectionalLights[0].Light.Illuminance = extreme;
		bright.Environment.Intensity = extreme;
		const glm::vec3 shown = render(bright, bad);
		CHECK((shown.r >= 0.0f && shown.r <= 1.0f));
		CHECK((shown.g >= 0.0f && shown.g <= 1.0f));
		CHECK((shown.b >= 0.0f && shown.b <= 1.0f));
	}
}

TEST_CASE("Renderer: the clear color is a display color at every exposure" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GlowingWall wall(device);
	const glm::vec3 background(0.1f, 0.2f, 0.3f);
	wall.View.ClearColor = glm::vec4(background, 1.0f);
	// A small bright object in the middle of the background.
	wall.Glow(500.0f);
	wall.Scene.DrawItems[0].Transform.Previous = wall.Scene.DrawItems[0].Transform.Current =
		Place(glm::vec3(0.0f), 0.5f);
	const auto corner = [&] { return glm::vec3(ReadBack(device, wall.Fixture.Target).GetPixel(2, 2)); };
	const auto checkBackground = [&](const char* what) {
		CAPTURE(what);
		const glm::vec3 shown = corner();
		for (int channel = 0; channel < 3; ++channel)
		{
			CHECK(shown[channel] == doctest::Approx(background[channel]).epsilon(0.005));
		}
	};

	// Fixed exposures, with and without compensation.
	wall.View.Post->Exposure = ExposureMode::Manual;
	for (const float ev100 : { -4.0f, 0.0f, 10.0f, 18.0f })
	{
		wall.View.Post->ExposureEV100 = ev100;
		for (const float compensation : { -3.0f, 0.0f, 3.0f })
		{
			wall.View.Post->ExposureCompensation = compensation;
			wall.Frame();
			checkBackground("manual");
		}
	}

	// Auto exposure meters the object alone and leaves the background as it is, however dark or bright the object.
	wall.View.Post->Exposure = ExposureMode::Auto;
	wall.View.Post->ExposureCompensation = 0.0f;
	for (const float luminance : { 2.0f, 500.0f, 20000.0f })
	{
		wall.Glow(luminance);
		wall.Scene.DrawItems[0].Transform.Previous = wall.Scene.DrawItems[0].Transform.Current =
			Place(glm::vec3(0.0f), 0.5f);
		wall.View.ResetHistory = true;
		CHECK(std::abs(wall.Frame() - std::log2(8.0f * luminance)) < 0.1f);
		checkBackground("auto");
		CHECK(wall.Shown() == doctest::Approx(1.0f / 9.6f).epsilon(0.08));
	}

	// A blended pane in front of the background: half of each.
	MaterialData pane;
	pane.Alpha = AlphaMode::Blend;
	pane.BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 0.5f);
	pane.Roughness = 1.0f;
	wall.Scene.DrawItems.push_back(MakeDraw(
		MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(glm::vec3(-1.4f, 1.4f, 0.0f), 1.0f),
		{ wall.Fixture.AddMaterial(pane) }));
	wall.View.Post->Exposure = ExposureMode::Manual;
	wall.View.Post->ExposureEV100 = 5.0f;
	wall.Frame();
	const Image blended = ReadBack(device, wall.Fixture.Target);
	CHECK(blended.GetPixel(10, 10).b == doctest::Approx(0.5f * background.b).epsilon(0.01));
}

TEST_CASE("Renderer: a visible sky is light and is metered" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GlowingWall wall(device);
	wall.View.ClearColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f); // behind the sky: never seen
	wall.Scene.Environment = wall.Fixture.AmbientSky(3000.0f);
	wall.Scene.Environment.SkyboxVisible = true;
	CHECK(std::abs(wall.Frame() - std::log2(8.0f * 3000.0f)) < 0.1f);
	const glm::vec4 shown = ReadBack(device, wall.Fixture.Target).GetPixel(5, 5);
	CHECK(shown.r == doctest::Approx(1.0f / 9.6f).epsilon(0.08));
	CHECK(shown.g == doctest::Approx(shown.r).epsilon(0.01));
}
