#include <doctest/doctest.h>

#include "Renderer/ShadowTestSupport.h"
#include "TestUtils/Golden.h"
#include "TestUtils/GpuTest.h"

#include <algorithm>
#include <cmath>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// The largest relative difference of two pictures' pixels.
	float LargestDifference(const Image& a, const Image& b)
	{
		float largest = 0.0f;
		for (uint32_t y = 0; y < a.GetHeight(); ++y)
		{
			for (uint32_t x = 0; x < a.GetWidth(); ++x)
			{
				const float value = a.GetPixel(x, y).g;
				largest = std::max(largest, std::abs(value - b.GetPixel(x, y).g) / std::max(b.GetPixel(x, y).g, 0.01f));
			}
		}
		return largest;
	}

	// The share of a disk of radius 1 that lies on the near side of a straight line at distance `s` from its centre:
	// what a disk-shaped filter or light sees of a half plane.
	float DiskShare(float s)
	{
		s = std::clamp(s, -1.0f, 1.0f);
		return 1.0f - (std::acos(s) - s * std::sqrt(1.0f - s * s)) / glm::pi<float>();
	}

	// A square plate of side 2 at `height`, under a sun at 45 degrees: its shadow covers |x| < 1, |z| < 1. Checks
	// the edge at z = 1 against the disk profile of a penumbra of radius `radius` (perpendicular to the light, which
	// lies across the edge's direction on the ground).
	void CheckPenumbra(GroundScene& ground, float radius)
	{
		const Image shadowed = ground.Render();
		const Image open = ground.RenderUnshadowed();
		const glm::uvec2 left = GroundScene::PixelOf(-0.5f, 0.0f);
		const glm::uvec2 right = GroundScene::PixelOf(0.5f, 0.0f);
		float worst = 0.0f;
		for (uint32_t y = GroundScene::PixelOf(0.0f, 1.0f - 1.3f * radius).y;
		     y <= GroundScene::PixelOf(0.0f, 1.0f + 1.3f * radius).y; ++y)
		{
			const float z = ((static_cast<float>(y) + 0.5f) / GroundScene::Pixels - 0.5f) * GroundScene::Extent;
			float visibility = 0.0f;
			for (uint32_t x = left.x; x < right.x; ++x)
			{
				visibility += shadowed.GetPixel(x, y).g / open.GetPixel(x, y).g;
			}
			visibility /= static_cast<float>(right.x - left.x);
			const float expected = DiskShare((z - 1.0f) / radius);
			CAPTURE(z);
			CHECK(visibility == doctest::Approx(expected).scale(1.0).epsilon(0.08));
			worst = std::max(worst, std::abs(visibility - expected));
		}
		MESSAGE("penumbra of radius " << radius << ": largest deviation " << worst);
	}
}

TEST_CASE("Renderer: PCF penumbrae are as wide as the softness" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	ground.Add(PrimitiveMesh::Plane, Place(glm::vec3(-2.0f, 2.0f, 0.0f), 2.0f));
	ground.AddSun(glm::vec3(1.0f, -1.0f, 0.0f));
	ground.Scene.Shadows.FilterSamples = 64;
	ground.Scene.Shadows.Distance = 20.0f;
	for (const float softness : { 0.2f, 0.4f })
	{
		ground.Scene.DirectionalLights[0].Light.ShadowSoftness = softness;
		CheckPenumbra(ground, softness);
	}
}

TEST_CASE("Renderer: PCSS penumbrae grow with the sun's size and the blocker's distance" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	// Height of the plate and the sun's angular diameter (degrees): twice as large penumbrae from either.
	for (const auto& [height, diameter] :
	     { std::pair{ 1.5f, 8.0f }, std::pair{ 1.5f, 16.0f }, std::pair{ 3.0f, 8.0f } })
	{
		CAPTURE(height);
		CAPTURE(diameter);
		GroundScene ground(device);
		ground.Add(PrimitiveMesh::Plane, Place(glm::vec3(-height, height, 0.0f), 2.0f));
		ground.AddSun(glm::vec3(1.0f, -1.0f, 0.0f));
		ground.Scene.Shadows.FilterSamples = 64;
		ground.Scene.Shadows.BlockerSamples = 64;
		ground.Scene.Shadows.Distance = 20.0f;
		DirectionalLightComponent& sun = ground.Scene.DirectionalLights[0].Light;
		sun.Filter = ShadowFilter::PCSS;
		sun.LightAngularDiameter = diameter;
		// The plate is height * sqrt(2) away along the light.
		CheckPenumbra(ground, height * std::sqrt(2.0f) * std::tan(0.5f * glm::radians(diameter)));
	}
}

TEST_CASE("Renderer: a box's shadow lies where the sun puts it" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	for (const ShadowDepthFormat format : { ShadowDepthFormat::D32, ShadowDepthFormat::D16 })
	{
		CAPTURE(static_cast<int>(format));
		GroundScene ground(device);
		ground.Scene.Shadows.DepthFormat = format;
		// A unit box floating one unit up, the sun at 45 degrees shining towards +x: its shadow spans x from
		// -0.5 to 1.5 and z from -0.5 to 0.5.
		ground.Add(PrimitiveMesh::Cube, Place(glm::vec3(-1.0f, 1.5f, 0.0f)));
		ground.AddSun(glm::vec3(1.0f, -1.0f, 0.0f));
		const Image shadowed = ground.Render();
		const Image open = ground.RenderUnshadowed();
		const auto visibility = [&](float x, float z) {
			return GroundScene::ValueAt(shadowed, x, z) / GroundScene::ValueAt(open, x, z);
		};
		CHECK(GroundScene::ValueAt(open, 0.5f, 0.0f) > 0.2f);
		CHECK(visibility(0.0f, 0.0f) == 0.0f);
		CHECK(visibility(1.0f, 0.3f) == 0.0f);
		CHECK(visibility(1.0f, -0.3f) == 0.0f);
		// Lit on every side of it.
		CHECK(visibility(2.0f, 0.0f) == 1.0f);
		CHECK(visibility(0.5f, 1.0f) == 1.0f);
		CHECK(visibility(0.5f, -1.0f) == 1.0f);
		// The edges are within the filter's width (0.03) and a pixel (0.0625) of where they belong.
		CHECK(visibility(1.40f, 0.0f) < 0.05f);
		CHECK(visibility(1.60f, 0.0f) > 0.95f);
		CHECK(visibility(1.0f, 0.40f) < 0.05f);
		CHECK(visibility(1.0f, 0.60f) > 0.95f);
	}
}

TEST_CASE("Renderer: the shadow of a box on the ground starts at its base" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	ground.Add(PrimitiveMesh::Cube, Place(glm::vec3(0.0f, 0.5f, 0.0f)));
	ground.AddSun(glm::vec3(1.0f, -1.0f, 0.0f));
	const Image shadowed = ground.Render();
	// No gap between the box's side at x = 0.5 and its shadow (no peter panning): every pixel from the first one
	// beside the box to the shadow's end is dark.
	for (float x = 0.53f; x < 1.4f; x += 0.0625f)
	{
		CAPTURE(x);
		CHECK(GroundScene::ValueAt(shadowed, x, 0.0f) < 0.02f);
	}
}

TEST_CASE("Renderer: lit surfaces do not shadow themselves at any angle of the sun" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	for (const float degrees : { 0.0f, 30.0f, 60.0f, 75.0f, 85.0f })
	{
		for (const ShadowDepthFormat format : { ShadowDepthFormat::D32, ShadowDepthFormat::D16 })
		{
			CAPTURE(degrees);
			CAPTURE(static_cast<int>(format));
			GroundScene ground(device);
			ground.Scene.Shadows.DepthFormat = format;
			ground.Scene.Shadows.Resolution = 1024;
			const float angle = glm::radians(degrees);
			ground.AddSun(glm::vec3(std::sin(angle), -std::cos(angle), 0.3f * std::sin(angle)));
			// The ground alone: it is in every cascade's map and must not darken itself anywhere (no acne, no seams).
			const Image shadowed = ground.Render();
			const Image open = ground.RenderUnshadowed();
			CHECK(LargestDifference(shadowed, open) < 0.005f);
		}
	}
}

TEST_CASE("Renderer: cascades join without seams over the depth of a view" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 256, 128, nvrhi::Format::RGBA16_FLOAT);
	RenderScene scene;
	scene.Rendering.Tonemap = Tonemapper::None;
	scene.AmbientOcclusion.Enabled = false;
	scene.Shadows.Distance = 60.0f;
	scene.Shadows.Resolution = 1024;
	scene.DrawItems.push_back(MakeDraw(MeshFactory::GetHandle(PrimitiveMesh::Plane), Place(glm::vec3(0.0f), 400.0f)));
	scene.DirectionalLights.push_back(MakeSun(glm::vec3(0.6f, -0.5f, -0.4f), 2.0f));
	CameraComponent camera;
	camera.Far = 100.0f;
	camera.ClearColor = glm::vec4(0.0f);
	const RenderView view = MakeView(glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.0f, 1.0f, -5.0f), camera, 2.0f);
	const SceneRenderStats stats = fixture.Render(scene, view);
	CHECK(stats.Cascades == 4);
	CHECK(stats.ShadowDraws >= 1);
	const Image shadowed = ReadBack(device, fixture.Target);
	scene.Shadows.Enabled = false;
	fixture.Render(scene, view);
	CHECK(LargestDifference(shadowed, ReadBack(device, fixture.Target)) < 0.005f);
}

TEST_CASE("Renderer: shadows end at the shadow distance, fading out" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	ground.Add(PrimitiveMesh::Cube, Place(glm::vec3(-1.0f, 1.5f, 0.0f)));
	ground.AddSun(glm::vec3(1.0f, -1.0f, 0.0f));
	const Image open = ground.RenderUnshadowed();
	const auto visibility = [&](float distance, float fade) {
		ground.Scene.Shadows.Distance = distance;
		ground.Scene.Shadows.DistanceFade = fade;
		return GroundScene::ValueAt(ground.Render(), 0.5f, 0.0f) / GroundScene::ValueAt(open, 0.5f, 0.0f);
	};
	// The ground is 10 units from the camera, whose near plane is at 1: shadows reach from 1 to 1 + distance.
	CHECK(visibility(20.0f, 0.0f) == 0.0f);
	CHECK(visibility(5.0f, 0.0f) == 1.0f);
	// Fading over the last half of 12 units (depth 6.5 to 13): the ground at 10 is (10 - 6.5) / 6.5 faded.
	CHECK(visibility(12.0f, 0.5f) == doctest::Approx(3.5f / 6.5f).epsilon(0.02));
}

TEST_CASE("Renderer: draws choose whether they cast and receive shadows" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	ground.Add(PrimitiveMesh::Cube, Place(glm::vec3(-1.0f, 1.5f, 0.0f)));
	ground.AddSun(glm::vec3(1.0f, -1.0f, 0.0f));
	const auto under = [&] { return GroundScene::ValueAt(ground.Render(), 0.5f, 0.0f); };
	CHECK(under() == 0.0f);
	ground.Scene.DrawItems[1].CastShadows = false;
	CHECK(under() > 0.2f);
	ground.Scene.DrawItems[1].CastShadows = true;
	ground.Scene.DrawItems[0].ReceiveShadows = false;
	CHECK(under() > 0.2f);
	ground.Scene.DrawItems[0].ReceiveShadows = true;
	ground.Scene.DirectionalLights[0].Light.CastShadows = false;
	CHECK(under() > 0.2f);
	ground.Scene.DirectionalLights[0].Light.CastShadows = true;

	// A blended surface casts none; a masked one casts what it shows.
	MaterialData material;
	material.BaseColor = glm::vec4(0.8f, 0.8f, 0.8f, 0.5f);
	material.Alpha = AlphaMode::Blend;
	ground.Scene.DrawItems[1].MaterialOverrides = { ground.Fixture.AddMaterial(material) };
	CHECK(under() > 0.2f);
	material.Alpha = AlphaMode::Mask;
	material.AlphaCutoff = 0.4f;
	ground.Scene.DrawItems[1].MaterialOverrides = { ground.Fixture.AddMaterial(material) };
	CHECK(under() == 0.0f);
	material.AlphaCutoff = 0.6f;
	ground.Scene.DrawItems[1].MaterialOverrides = { ground.Fixture.AddMaterial(material) };
	CHECK(under() > 0.2f);
}

TEST_CASE("Renderer: the brightest sun that casts shadows casts them" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	ground.Add(PrimitiveMesh::Cube, Place(glm::vec3(0.0f, 1.5f, 0.0f)));
	ground.Scene.DirectionalLights.push_back(MakeSun(glm::vec3(1.0f, -1.0f, 0.0f), 1.0f));
	ground.Scene.DirectionalLights.push_back(MakeSun(glm::vec3(-1.0f, -1.0f, 0.0f), 3.0f));
	const Image image = ground.Render();
	// The brighter sun's shadow (at -1.5) is darker than what only the dimmer one would leave: it shines there alone.
	const float open = GroundScene::ValueAt(image, 0.0f, 3.0f);
	CHECK(GroundScene::ValueAt(image, -1.5f, 0.0f) == doctest::Approx(open * 0.25f).epsilon(0.01));
	CHECK(GroundScene::ValueAt(image, 1.5f, 0.0f) == doctest::Approx(open).epsilon(0.01));
}

TEST_CASE("Renderer: the cascade view colors what each cascade shades" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 192, 128);
	RenderScene scene;
	scene.Shadows.Distance = 40.0f;
	scene.Shadows.SplitLambda = 0.0f; // even splits: every 10 units
	scene.Shadows.Resolution = 1024;
	scene.DrawItems.push_back(MakeDraw(MeshFactory::GetHandle(PrimitiveMesh::Plane), Place(glm::vec3(0.0f), 200.0f)));
	for (int i = 0; i < 6; ++i)
	{
		const float distance = 3.0f * std::exp2(static_cast<float>(i) * 0.65f);
		scene.DrawItems.push_back(MakeDraw(
			MeshFactory::GetHandle(PrimitiveMesh::Cube), Place(glm::vec3(i % 2 == 0 ? -2.0f : 2.0f, 0.5f, -distance))));
	}
	scene.DirectionalLights.push_back(MakeSun(glm::vec3(0.5f, -1.0f, 0.2f), 2.0f));
	CameraComponent camera;
	camera.Far = 100.0f;
	RenderView view = MakeView(glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(0.0f, 1.0f, -8.0f), camera, 1.5f);
	view.DebugView = RenderDebugView::Cascades;
	fixture.Render(scene, view);
	const Image image = ReadBack(device, fixture.Target);
	// The nearest ground (bottom) is in the first, red cascade.
	const glm::vec4 nearest = image.GetPixel(96, 127);
	CHECK(nearest.r == doctest::Approx(1.0f).epsilon(0.01));
	CHECK(nearest.g == doctest::Approx(0.3f).epsilon(0.02));
	CheckGoldenTexture(device, fixture.Target, "ShadowCascades");

	view.DebugView = RenderDebugView::ShadowMap;
	fixture.Render(scene, view);
	CheckGoldenTexture(device, fixture.Target, "ShadowMapView");
}

TEST_CASE("Renderer: a sphere's soft shadow on a plane matches its golden image" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	ground.Add(PrimitiveMesh::Sphere, Place(glm::vec3(-1.0f, 1.2f, 0.0f), 2.0f));
	ground.AddSun(glm::vec3(1.0f, -1.3f, 0.6f));
	ground.Scene.DirectionalLights[0].Light.ShadowSoftness = 0.12f;
	ground.Fixture.Render(ground.Scene, ground.View);
	CheckGoldenTexture(device, ground.Fixture.Target, "ShadowSpherePcf");
}

TEST_CASE(
	"Renderer: a sphere's contact-hardening shadow on a plane matches its golden image" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	// A tall box resting on the ground and a sphere above it: sharp where they touch, soft far from the blocker.
	ground.Add(
		PrimitiveMesh::Cube,
		glm::translate(glm::mat4(1.0f), glm::vec3(-2.0f, 1.5f, -1.5f))
			* glm::scale(glm::mat4(1.0f), glm::vec3(0.4f, 3.0f, 0.4f)));
	ground.Add(PrimitiveMesh::Sphere, Place(glm::vec3(-1.0f, 1.6f, 1.2f), 1.4f));
	ground.AddSun(glm::vec3(1.0f, -1.1f, 0.3f));
	ground.Scene.DirectionalLights[0].Light.Filter = ShadowFilter::PCSS;
	ground.Scene.DirectionalLights[0].Light.LightAngularDiameter = 8.0f;
	ground.Fixture.Render(ground.Scene, ground.View);
	CheckGoldenTexture(device, ground.Fixture.Target, "ShadowSpherePcss");
}
