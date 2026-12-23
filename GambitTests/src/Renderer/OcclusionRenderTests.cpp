#include <doctest/doctest.h>

#include "Renderer/ShadowTestSupport.h"
#include "TestUtils/Golden.h"
#include "TestUtils/GpuTest.h"

#include <chrono>
#include <cmath>
#include <format>
#include <limits>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	Image ReadOcclusion(GraphicsDevice& device, const RenderFixture& fixture, const RenderView& view)
	{
		const ViewTargets* targets = fixture.Renderer.FindViewTargets(view.ViewId);
		REQUIRE(targets != nullptr);
		REQUIRE(targets->AmbientOcclusion != nullptr);
		return ReadBack(device, targets->AmbientOcclusion);
	}

	// A wall of this height along z, its face at x = 0, on the ground seen from above.
	void AddWall(GroundScene& ground, float height)
	{
		ground.Add(
			PrimitiveMesh::Cube,
			glm::translate(glm::mat4(1.0f), glm::vec3(-1.0f, 0.5f * height, 0.0f))
				* glm::scale(glm::mat4(1.0f), glm::vec3(2.0f, height, 30.0f)));
	}

	// The occlusion of the ground at x, averaged over a band of rows (the noise is per pixel).
	float GroundOcclusion(const Image& occlusion, uint32_t column)
	{
		float sum = 0.0f;
		for (uint32_t y = 32; y < 96; ++y)
		{
			sum += occlusion.GetPixel(column, y).r;
		}
		return sum / 64.0f;
	}

	// A corner of two walls with three steps, seen from the front and above.
	RenderScene Stairs(RenderFixture& fixture)
	{
		MaterialData white;
		white.BaseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f);
		white.Roughness = 1.0f;
		const AssetHandle material = fixture.AddMaterial(white);
		RenderScene scene;
		scene.Environment = fixture.AmbientSky(1.0f);
		scene.AmbientOcclusion.Radius = 0.7f;
		const auto box = [&](const glm::vec3& low, const glm::vec3& high) {
			scene.DrawItems.push_back(MakeDraw(
				MeshFactory::GetHandle(PrimitiveMesh::Cube),
				glm::translate(glm::mat4(1.0f), 0.5f * (low + high)) * glm::scale(glm::mat4(1.0f), high - low),
				{ material }));
		};
		box({ -3.0f, -0.2f, -3.0f }, { 3.0f, 0.0f, 3.0f }); // floor
		box({ -3.0f, 0.0f, -3.0f }, { 3.0f, 3.0f, -2.0f }); // back wall
		box({ -3.0f, 0.0f, -2.0f }, { -2.0f, 3.0f, 3.0f }); // left wall
		box({ -0.5f, 0.0f, -2.0f }, { 2.0f, 0.4f, 0.0f });  // steps
		box({ -0.5f, 0.4f, -2.0f }, { 2.0f, 0.8f, -0.7f });
		box({ -0.5f, 0.8f, -2.0f }, { 2.0f, 1.2f, -1.4f });
		scene.DrawItems.push_back(MakeDraw(
			MeshFactory::GetHandle(PrimitiveMesh::Sphere), Place(glm::vec3(-1.2f, 0.4f, 0.5f), 0.8f), { material }));
		return scene;
	}

	RenderView StairsView()
	{
		CameraComponent camera;
		camera.VerticalFOV = 45.0f;
		return MakeView(glm::vec3(2.5f, 3.5f, 4.5f), glm::vec3(-0.5f, 0.3f, -0.8f), camera, 1.5f);
	}
}

TEST_CASE("Renderer: the occlusion beside a wall matches the sky the wall hides" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	for (const bool half : { false, true })
	{
		for (const float height : { 0.5f, 1.0f })
		{
			CAPTURE(half);
			CAPTURE(height);
			ground.Clear();
			AddWall(ground, height);
			AmbientOcclusionSettings& occlusion = ground.Scene.AmbientOcclusion;
			occlusion.Enabled = true;
			occlusion.HalfResolution = half;
			occlusion.Radius = 4.0f;
			occlusion.Falloff = 0.0f;
			occlusion.Slices = 8;
			occlusion.Steps = 16;
			ground.Fixture.Render(ground.Scene, ground.View);
			const Image image = ReadOcclusion(device, ground.Fixture, ground.View);
			for (const float distance : { 0.25f, 0.5f, 1.0f, 2.0f })
			{
				CAPTURE(distance);
				const uint32_t column = GroundScene::PixelOf(distance, 0.0f).x;
				const float d = (static_cast<float>(column) + 0.5f) / GroundScene::Pixels * GroundScene::Extent - 4.0f;
				// A long wall covers this share of the cosine-weighted hemisphere.
				const float expected = 1.0f - 0.5f * (1.0f - d / std::sqrt(d * d + height * height));
				const float measured = GroundOcclusion(image, column);
				MESSAGE("height " << height << ", distance " << d << ": " << measured << " for " << expected);
				CHECK(std::abs(measured - expected) < 0.04f);
			}
			// Nothing stands above the top of the wall.
			CHECK(GroundOcclusion(image, GroundScene::PixelOf(-1.0f, 0.0f).x) == doctest::Approx(1.0f).epsilon(0.001));
		}
	}
}

TEST_CASE("Renderer: flat surfaces are unoccluded at any angle" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 64, 64);
	for (const float facing : { 1.0f, 0.4f, 0.1f })
	{
		for (const float radius : { 0.1f, 0.5f, 3.0f })
		{
			CAPTURE(facing);
			CAPTURE(radius);
			CameraComponent camera;
			camera.VerticalFOV = 60.0f;
			const RenderView view = MakeView(
				3.0f * glm::vec3(std::sqrt(1.0f - facing * facing), 0.0f, facing), glm::vec3(0.0f), camera, 1.0f);
			RenderScene scene;
			scene.AmbientOcclusion.Radius = radius;
			scene.DrawItems = { MakeDraw(MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(glm::vec3(0.0f), 2.0f)) };
			CHECK(fixture.Render(scene, view).AmbientOcclusion);
			const Image image = ReadOcclusion(device, fixture, view);
			float lowest = 1.0f;
			for (uint32_t y = 0; y < 64; ++y)
			{
				for (uint32_t x = 0; x < 64; ++x)
				{
					lowest = std::min(lowest, image.GetPixel(x, y).r);
				}
			}
			CHECK(lowest > 0.995f);
		}
	}
}

TEST_CASE("Renderer: occlusion reaches as far in the world at any number of pixels" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	// The same 0.8 by 0.4 units of ground from above, at 80 and at 640 pixels per unit.
	const auto beside = [&](uint32_t width) {
		RenderFixture fixture(device, width, width / 2);
		RenderScene scene;
		scene.AmbientOcclusion.Radius = 1.0f;
		scene.AmbientOcclusion.Falloff = 0.0f;
		scene.AmbientOcclusion.Slices = 4;
		scene.AmbientOcclusion.Steps = 12;
		scene.DrawItems.push_back(
			MakeDraw(MeshFactory::GetHandle(PrimitiveMesh::Plane), Place(glm::vec3(0.0f), 40.0f)));
		// A wall half a unit high, its face at x = 0.
		scene.DrawItems.push_back(MakeDraw(
			MeshFactory::GetHandle(PrimitiveMesh::Cube),
			glm::translate(glm::mat4(1.0f), glm::vec3(-1.0f, 0.25f, 0.0f))
				* glm::scale(glm::mat4(1.0f), glm::vec3(2.0f, 0.5f, 30.0f))));
		CameraComponent camera;
		camera.Projection = ProjectionType::Orthographic;
		camera.OrthoSize = 0.4f;
		const RenderView view = MakeView(glm::vec3(0.3f, 10.0f, 0.0f), glm::vec3(0.3f, 0.0f, 0.0f), camera, 2.0f);
		fixture.Render(scene, view);
		const Image image = ReadOcclusion(device, fixture, view);
		// The ground 0.45 units from the wall: 288 of the smaller pixels.
		float sum = 0.0f;
		const uint32_t middle = width / 4;
		for (uint32_t y = middle - width / 32; y < middle + width / 32; ++y)
		{
			sum += image.GetPixel(width * 11 / 16, y).r;
		}
		return sum / static_cast<float>(width / 16);
	};
	const float coarse = beside(64);
	CHECK(coarse < 0.97f);
	CHECK(beside(512) == doctest::Approx(coarse).epsilon(0.02));
}

TEST_CASE("Renderer: occlusion does not depend on where an orthographic camera stands" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	AddWall(ground, 1.0f);
	ground.Scene.AmbientOcclusion.Enabled = true;
	ground.Scene.AmbientOcclusion.Radius = 3.0f;
	const auto from = [&](float height, bool half) {
		CameraComponent camera;
		camera.Projection = ProjectionType::Orthographic;
		camera.OrthoSize = GroundScene::Extent;
		// The same slice of the world from any height.
		camera.Near = height - 5.0f;
		camera.Far = height + 5.0f;
		ground.Scene.AmbientOcclusion.HalfResolution = half;
		const RenderView view = MakeView(glm::vec3(0.0f, height, 0.0f), glm::vec3(0.0f, -10.0f, 0.0f), camera, 1.0f);
		ground.Fixture.Render(ground.Scene, view);
		return ReadOcclusion(device, ground.Fixture, view);
	};
	for (const bool half : { false, true })
	{
		CAPTURE(half);
		const Image above = from(10.0f, half);
		CHECK(GroundOcclusion(above, GroundScene::PixelOf(0.2f, 0.0f).x) < 0.8f);
		for (const float height : { 100.0f, 5.5f })
		{
			CAPTURE(height);
			const Image other = from(height, half);
			float largest = 0.0f;
			for (uint32_t y = 0; y < GroundScene::Pixels; ++y)
			{
				for (uint32_t x = 0; x < GroundScene::Pixels; ++x)
				{
					largest = std::max(largest, std::abs(other.GetPixel(x, y).r - above.GetPixel(x, y).r));
				}
			}
			CHECK(largest < 0.02f);
		}
	}
}

TEST_CASE("Renderer: occlusion dims ambient light only, and only opaque surfaces" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	AddWall(ground, 1.0f);
	// Seen from above, only the wall's top shows: the radius has to reach up to it.
	ground.Scene.AmbientOcclusion.Radius = 3.0f;
	const auto at = [&](bool enabled) {
		ground.Scene.AmbientOcclusion.Enabled = enabled;
		return GroundScene::ValueAt(ground.Render(), 0.15f, 0.0f);
	};
	// The sun comes from the open side, so nothing is in shadow there.
	ground.AddSun(glm::vec3(-1.0f, -1.0f, 0.0f));
	CHECK(at(true) == at(false));
	ground.Scene.DirectionalLights.clear();
	ground.Scene.Environment = ground.Fixture.AmbientSky(1.0f);
	const float open = at(false);
	CHECK(open > 0.2f);
	const float occluded = at(true);
	CHECK(occluded < 0.75f * open);
	ground.Scene.AmbientOcclusion.Intensity = 2.0f;
	CHECK(at(true) == doctest::Approx(occluded * occluded / open).epsilon(0.05));
	ground.Scene.AmbientOcclusion.Intensity = 0.0f;
	CHECK(at(true) == open);
	ground.Scene.AmbientOcclusion.Intensity = 1.0f;

	// A blended surface over the corner is not in the depth prepass and takes no occlusion.
	MaterialData glass;
	glass.BaseColor = glm::vec4(0.8f, 0.8f, 0.8f, 0.999f);
	glass.Alpha = AlphaMode::Blend;
	ground.Add(PrimitiveMesh::Plane, Place(glm::vec3(0.5f, 0.01f, 0.0f)));
	ground.Scene.DrawItems.back().MaterialOverrides = { ground.Fixture.AddMaterial(glass) };
	CHECK(at(true) == doctest::Approx(at(false)).epsilon(0.002));
}

TEST_CASE("Renderer: occlusion follows settings, view sizes and broken values" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 96, 64);
	RenderScene scene = Stairs(fixture);
	RenderView view = StairsView();
	CHECK(fixture.Render(scene, view).AmbientOcclusion);
	const Image full = ReadOcclusion(device, fixture, view);
	CHECK(full.GetWidth() == 96);

	// Half resolution says nearly the same.
	scene.AmbientOcclusion.HalfResolution = true;
	fixture.Render(scene, view);
	const Image half = ReadOcclusion(device, fixture, view);
	REQUIRE(half.GetWidth() == 96);
	float difference = 0.0f;
	for (uint32_t y = 0; y < 64; ++y)
	{
		for (uint32_t x = 0; x < 96; ++x)
		{
			difference += std::abs(half.GetPixel(x, y).r - full.GetPixel(x, y).r);
		}
	}
	CHECK(difference / (96.0f * 64.0f) < 0.03f);

	// Odd sizes, and switching while earlier frames are still in flight.
	const nvrhi::TextureHandle small = CreateTarget(device, 33, 17, nvrhi::Format::SRGBA8_UNORM);
	const nvrhi::FramebufferHandle smallBuffer =
		device.GetNvrhiDevice()->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(small));
	for (const bool halfResolution : { true, false, true })
	{
		scene.AmbientOcclusion.HalfResolution = halfResolution;
		REQUIRE(fixture.Renderer.Render(scene, view, 1.0f, smallBuffer).HasValue());
		fixture.Render(scene, view);
	}

	scene.AmbientOcclusion.Enabled = false;
	CHECK_FALSE(fixture.Render(scene, view).AmbientOcclusion);
	CHECK(fixture.Renderer.FindViewTargets(view.ViewId)->AmbientOcclusion == nullptr);
	view.DebugView = RenderDebugView::AmbientOcclusion;
	fixture.Render(scene, view);
	CHECK(ReadBack(device, fixture.Target).GetPixel(48, 40).r == 1.0f);

	constexpr float Nan = std::numeric_limits<float>::quiet_NaN();
	scene.AmbientOcclusion = { .Enabled = true,
		                       .HalfResolution = false,
		                       .Radius = Nan,
		                       .Intensity = 1e20f,
		                       .Falloff = -4.0f,
		                       .Slices = 1000000,
		                       .Steps = 0,
		                       .BlurRadius = 4000000000u,
		                       .BlurTolerance = 0.0f };
	view.DebugView = RenderDebugView::None;
	CHECK(fixture.Render(scene, view).AmbientOcclusion);
}

TEST_CASE("Renderer: the occlusion of a corner with stairs matches its golden image" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 192, 128);
	const RenderScene scene = Stairs(fixture);
	RenderView view = StairsView();
	fixture.Render(scene, view);
	CheckGoldenTexture(device, fixture.Target, "OcclusionStairsApplied");
	view.DebugView = RenderDebugView::AmbientOcclusion;
	fixture.Render(scene, view);
	CheckGoldenTexture(device, fixture.Target, "OcclusionStairs");
}

TEST_CASE(
	"Renderer: a scene with every shadow and occlusion renders at 1280x720 (frame time)" * doctest::test_suite("slow"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 1280, 720);
	// The stairs under a soft sun with contact hardening, two point and two spot lights that all cast, a sky,
	// occlusion at full resolution, auto exposure and bloom: every pass of the renderer.
	RenderScene scene = Stairs(fixture);
	scene.DirectionalLights.push_back(MakeSun(glm::vec3(-0.4f, -1.0f, -0.3f), 2.0f));
	scene.DirectionalLights[0].Light.Filter = ShadowFilter::PCSS;
	for (const float x : { -1.0f, 1.5f })
	{
		RenderPointLight point;
		point.Light.Intensity = 40.0f;
		point.Transform.Previous = point.Transform.Current = Place(glm::vec3(x, 2.0f, 1.0f));
		scene.PointLights.push_back(point);
		RenderSpotLight spot;
		spot.Light.Intensity = 40.0f;
		spot.Light.OuterConeAngle = 45.0f;
		spot.Transform.Previous = spot.Transform.Current =
			Facing(glm::vec3(x, 3.0f, -0.5f), glm::vec3(0.0f, -1.0f, 0.0f));
		scene.SpotLights.push_back(spot);
	}
	RenderView view = StairsView();
	view.Post.emplace();
	view.Post->Exposure = ExposureMode::Auto;
	view.Post->BloomIntensity = 0.05f;
	const SceneRenderStats stats = fixture.Render(scene, view); // creates the pipelines, targets and GPU copies
	CHECK(stats.Cascades == 4);
	CHECK(stats.ShadowedLocalLights == 4);
	CHECK(stats.AmbientOcclusion);
	device.WaitIdle();

	constexpr int Frames = 3;
	const auto start = std::chrono::steady_clock::now();
	for (int frame = 0; frame < Frames; ++frame)
	{
		fixture.Render(scene, view);
		device.WaitIdle(); // CPU and GPU time of a frame, as nothing overlaps
	}
	const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
	MESSAGE(std::format(
		"everything on at 1280x720 on '{}': {:.1f} ms per frame, {} shadow draws", device.GetInfo().Name,
		elapsed.count() / Frames, stats.ShadowDraws));
}
