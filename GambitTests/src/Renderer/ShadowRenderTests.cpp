#include <doctest/doctest.h>

#include "Renderer/ShadowTestSupport.h"
#include "TestUtils/Golden.h"
#include "TestUtils/GpuTest.h"

#include "Gambit/Renderer/MeshUtils.h"
#include "Gambit/Renderer/Passes/ShadowPass.h"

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

	// A point light of `lumens`, or a spot light pointing along `direction` with a cone of 60 degrees.
	RenderPointLight MakeBulb(const glm::vec3& position, float lumens = 500.0f)
	{
		RenderPointLight bulb;
		bulb.Light.Intensity = lumens;
		bulb.Light.Range = 0.0f;
		bulb.Transform.Previous = bulb.Transform.Current = Place(position);
		return bulb;
	}

	RenderSpotLight MakeSpot(const glm::vec3& position, const glm::vec3& direction, float lumens = 500.0f)
	{
		RenderSpotLight spot;
		spot.Light.Intensity = lumens;
		spot.Light.Range = 0.0f;
		spot.Light.InnerConeAngle = 55.0f;
		spot.Light.OuterConeAngle = 60.0f;
		spot.Transform.Previous = spot.Transform.Current = Facing(position, direction);
		return spot;
	}

	float Visibility(const Image& shadowed, const Image& open, float x, float z)
	{
		return GroundScene::ValueAt(shadowed, x, z) / GroundScene::ValueAt(open, x, z);
	}

	// The ground as hills and hollows 0.4 units deep with smooth normals, steepest at 27 degrees, of `cells` by `cells`
	// quads.
	MeshData MakeHills(uint32_t cells)
	{
		MeshData mesh = MeshFactory::CreatePlane(glm::vec2(GroundScene::Extent), cells);
		constexpr float Turns = 2.5f; // radians per unit
		constexpr float Height = 0.2f;
		for (size_t vertex = 0; vertex < mesh.Positions.size(); ++vertex)
		{
			glm::vec3& position = mesh.Positions[vertex];
			const float x = Turns * position.x;
			const float z = Turns * position.z;
			position.y = Height * std::sin(x) * std::cos(z);
			mesh.Normals[vertex] = glm::normalize(glm::vec3(
				-Turns * Height * std::cos(x) * std::cos(z), 1.0f, Turns * Height * std::sin(x) * std::sin(z)));
		}
		MeshUtils::ComputeBounds(mesh);
		return mesh;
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
	GroundScene ground(device);
	// Height of the plate and the sun's angular diameter (degrees): twice as large penumbrae from either.
	for (const auto& [height, diameter] :
	     { std::pair{ 1.5f, 8.0f }, std::pair{ 1.5f, 16.0f }, std::pair{ 3.0f, 8.0f } })
	{
		CAPTURE(height);
		CAPTURE(diameter);
		ground.Clear();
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
	GroundScene ground(device);
	for (const ShadowDepthFormat format : { ShadowDepthFormat::D32, ShadowDepthFormat::D16 })
	{
		CAPTURE(static_cast<int>(format));
		ground.Clear();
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
	GroundScene ground(device);
	ground.Scene.Shadows.Resolution = 1024;
	for (const float degrees : { 0.0f, 30.0f, 60.0f, 75.0f, 85.0f })
	{
		const float angle = glm::radians(degrees);
		ground.Clear();
		ground.AddSun(glm::vec3(std::sin(angle), -std::cos(angle), 0.3f * std::sin(angle)));
		const Image open = ground.RenderUnshadowed();
		for (const ShadowDepthFormat format : { ShadowDepthFormat::D32, ShadowDepthFormat::D16 })
		{
			CAPTURE(degrees);
			CAPTURE(static_cast<int>(format));
			ground.Scene.Shadows.DepthFormat = format;
			// The ground alone: it is in every cascade's map and must not darken itself anywhere (no acne, no seams).
			CHECK(LargestDifference(ground.Render(), open) < 0.005f);
		}
	}
}

// The filter reaches from one triangle to the next, and in a hollow the next one stands above the plane of the first.
// The maps cannot tell that from something in the way, which darkened every hollow along the edges of its triangles.
TEST_CASE("Renderer: smooth meshes do not shadow themselves along their triangles" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	const auto add = [&ground](const MeshData& mesh) {
		const AssetHandle handle(ground.Fixture.NextHandle++);
		ground.Fixture.Project.Assets.RegisterBuiltinAsset(
			handle, AssetType::Mesh, std::format("Test/{}", handle.ToString()),
			[mesh] { return Ref<Asset>(CreateRef<MeshSource>(mesh)); });
		return handle;
	};
	MaterialData sheet;
	sheet.BaseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f);
	sheet.Roughness = 1.0f;
	sheet.DoubleSided = true;
	const AssetHandle doubleSided = ground.Fixture.AddMaterial(sheet);
	const glm::mat4 above = ground.View.View;
	const glm::mat4 below = glm::lookAtRH(glm::vec3(0.0f, -10.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f));
	const AssetHandle coarse = add(MakeHills(32));
	const AssetHandle fine = add(MakeHills(64));
	const AssetHandle ball = add(MeshFactory::CreateSphere(3.0f, 24, 12));
	struct Case
	{
		std::string_view Name;
		AssetHandle Mesh;
		AssetHandle Material;
		bool Below; // seen and lit from there: the back of the triangles
		float Softness;
	};
	const auto check = [&](const Case& at) {
		CAPTURE(at.Name);
		CAPTURE(at.Softness);
		ground.Scene.DrawItems = { MakeDraw(at.Mesh, glm::mat4(1.0f), { at.Material }) };
		ground.View.View = at.Below ? below : above;
		const Image shadowed = ground.Render();
		const Image open = ground.RenderUnshadowed();
		float darkest = 1.0f;
		for (uint32_t y = 0; y < GroundScene::Pixels; ++y)
		{
			for (uint32_t x = 0; x < GroundScene::Pixels; ++x)
			{
				// (Not where the light only grazes the surface.)
				if (open.GetPixel(x, y).g > 0.05f)
				{
					darkest = std::min(darkest, shadowed.GetPixel(x, y).g / open.GetPixel(x, y).g);
				}
			}
		}
		CHECK(darkest > 0.96f);
	};
	for (const bool local : { false, true })
	{
		CAPTURE(local);
		for (const Case& at : {
				 Case{ "coarse", coarse, ground.White, false, 0.03f },
				 Case{ "coarse", coarse, ground.White, false, 0.1f },
				 Case{ "coarse, double-sided", coarse, doubleSided, false, 0.1f },
				 Case{ "coarse, from below", coarse, doubleSided, true, 0.1f },
				 Case{ "fine", fine, ground.White, false, 0.1f },
				 Case{ "fine", fine, ground.White, false, 0.2f },
				 Case{ "ball", ball, ground.White, false, 0.1f },
			 })
		{
			ground.Clear();
			const float side = at.Below ? -1.0f : 1.0f;
			if (local)
			{
				ground.Scene.PointLights.push_back(MakeBulb(glm::vec3(3.0f, side * 7.0f, 2.0f), 5000.0f));
				ground.Scene.PointLights[0].Light.ShadowSoftness = at.Softness;
			}
			else
			{
				ground.AddSun(glm::vec3(-0.5f, -side, -0.3f));
				ground.Scene.DirectionalLights[0].Light.ShadowSoftness = at.Softness;
			}
			check(at);
		}
	}

	// What stands in a hollow still casts a shadow from its foot on: the hollow's middle is at (-0.63, 0).
	ground.Clear();
	ground.View.View = above;
	ground.AddSun(glm::vec3(1.0f, -1.0f, 0.0f));
	ground.Scene.DrawItems = { MakeDraw(coarse, glm::mat4(1.0f), { ground.White }) };
	ground.Add(
		PrimitiveMesh::Cube,
		glm::translate(glm::mat4(1.0f), glm::vec3(-0.68f, 0.3f, 0.0f))
			* glm::scale(glm::mat4(1.0f), glm::vec3(0.1f, 1.2f, 0.8f)));
	const Image shadowed = ground.Render();
	for (float x = -0.57f; x < -0.1f; x += 0.0625f)
	{
		CAPTURE(x);
		CHECK(GroundScene::ValueAt(shadowed, x, 0.0f) < 0.02f);
	}
}

TEST_CASE("Renderer: a wide filter follows the ground under a grazing sun" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	ground.AddSun(glm::vec3(0.0f, -1.0f, 0.0f));
	ground.Scene.DirectionalLights[0].Light.ShadowSoftness = 0.3f;
	ground.Scene.DirectionalLights[0].Light.LightAngularDiameter = 5.0f;
	for (const float elevation : { 5.0f, 2.0f })
	{
		const float angle = glm::radians(elevation);
		const glm::mat4 facing = Facing(glm::vec3(0.0f), glm::vec3(std::cos(angle), -std::sin(angle), 0.2f));
		ground.Scene.DirectionalLights[0].Transform.Previous = facing;
		ground.Scene.DirectionalLights[0].Transform.Current = facing;
		const Image open = ground.RenderUnshadowed();
		for (const ShadowFilter filter : { ShadowFilter::PCF, ShadowFilter::PCSS })
		{
			CAPTURE(elevation);
			CAPTURE(static_cast<int>(filter));
			ground.Scene.DirectionalLights[0].Light.Filter = filter;
			CHECK(LargestDifference(ground.Render(), open) < 0.01f);
		}
	}
}

TEST_CASE(
	"Renderer: a ground of many kilometres neither shadows itself nor blurs its shadows" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	ground.Scene.DrawItems[0] =
		MakeDraw(MeshFactory::GetHandle(PrimitiveMesh::Plane), Place(glm::vec3(0.0f), 50000.0f), { ground.White });
	ground.AddSun(glm::vec3(1.0f, -0.5f, 0.3f));
	ground.Scene.DirectionalLights[0].Light.Filter = ShadowFilter::PCSS;
	ground.Scene.Shadows.DepthFormat = ShadowDepthFormat::D16;
	const Image open = ground.RenderUnshadowed();
	CHECK(LargestDifference(ground.Render(), open) < 0.005f);
	// A unit box floating one unit up: the middle of its shadow, two units along the sun per unit of height.
	ground.Add(PrimitiveMesh::Cube, Place(glm::vec3(-3.0f, 1.5f, 0.0f)));
	const Image shadowed = ground.Render();
	for (float z = 0.6f; z < 1.3f; z += 0.0625f)
	{
		CAPTURE(z);
		CHECK(Visibility(shadowed, open, 0.0f, z) == 0.0f);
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
	// The front of the second box is turned away from the sun: as dark as shadow up to its top edge.
	for (const uint32_t y : { 88u, 92u, 100u })
	{
		CAPTURE(y);
		CHECK(image.GetPixel(144, y).r == doctest::Approx(0.3f).epsilon(0.02));
	}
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

TEST_CASE("Renderer: point and spot lights throw the shadow their position gives" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	// The same scene in the size of a room and of a coin: the light is one centimetre above the plate then.
	for (const float scale : { 1.0f, 0.005f })
	{
		CameraComponent camera;
		camera.Projection = ProjectionType::Orthographic;
		camera.OrthoSize = GroundScene::Extent * scale;
		camera.Far = 30.0f;
		camera.ClearColor = glm::vec4(0.0f);
		ground.View = MakeView(glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(0.0f), camera, 1.0f);
		for (const bool spot : { false, true })
		{
			CAPTURE(scale);
			CAPTURE(spot);
			ground.Clear();
			// The light at (-2, 4, 0), a plate of side 1 halfway down: its shadow is twice its size, |x|, |z| < 1.
			ground.Add(PrimitiveMesh::Plane, Place(glm::vec3(-1.0f, 2.0f, 0.0f) * scale, scale));
			const glm::vec3 position = glm::vec3(-2.0f, 4.0f, 0.0f) * scale;
			if (spot)
			{
				ground.Scene.SpotLights.push_back(MakeSpot(position, glm::vec3(0.0f, -1.0f, 0.0f)));
				ground.Scene.SpotLights[0].Light.Intensity *= scale * scale;
				ground.Scene.SpotLights[0].Light.ShadowSoftness *= scale;
			}
			else
			{
				ground.Scene.PointLights.push_back(MakeBulb(position));
				ground.Scene.PointLights[0].Light.Intensity *= scale * scale;
				ground.Scene.PointLights[0].Light.ShadowSoftness *= scale;
			}
			const Image shadowed = ground.Render();
			const Image open = ground.RenderUnshadowed();
			CHECK(GroundScene::ValueAt(open, 0.0f, 0.0f) > 0.2f);
			// (The plate itself hides the shadow left of x = -0.5.)
			for (const float x : { -0.35f, 0.0f, 0.85f })
			{
				CHECK(Visibility(shadowed, open, x, 0.0f) == 0.0f);
				CHECK(Visibility(shadowed, open, x, 1.2f) == 1.0f);
				CHECK(Visibility(shadowed, open, x, -1.2f) == 1.0f);
				CHECK(Visibility(shadowed, open, x, 0.85f) == 0.0f);
			}
			CHECK(Visibility(shadowed, open, 1.2f, 0.0f) == 1.0f);
		}
	}
}

TEST_CASE("Renderer: a point light casts shadows on all sides" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	// A bulb one unit up, posts of height 0.5 around it: each shades the ground from its far side on.
	for (const glm::vec2 at : { glm::vec2(1.5f, 0.0f), glm::vec2(-1.5f, 0.0f), glm::vec2(0.0f, 1.5f),
	                            glm::vec2(0.0f, -1.5f), glm::vec2(1.5f, 1.5f) })
	{
		ground.Add(PrimitiveMesh::Cube, Place(glm::vec3(at.x, 0.25f, at.y), 0.5f));
	}
	ground.Scene.PointLights.push_back(MakeBulb(glm::vec3(0.0f, 1.0f, 0.0f), 100.0f));
	const Image shadowed = ground.Render();
	const Image open = ground.RenderUnshadowed();
	for (const glm::vec2 direction :
	     { glm::vec2(1, 0), glm::vec2(-1, 0), glm::vec2(0, 1), glm::vec2(0, -1), glm::vec2(1, 1) })
	{
		CAPTURE(direction.x);
		CAPTURE(direction.y);
		const auto at = [&](float distance) {
			const glm::vec2 point = direction * distance;
			return Visibility(shadowed, open, point.x, point.y);
		};
		CHECK(at(0.7f) == 1.0f);
		CHECK(at(1.9f) == 0.0f);
		CHECK(at(2.4f) == 0.0f);
	}
}

TEST_CASE("Renderer: point and spot lights do not shadow the surfaces they light" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	struct Case
	{
		float Height;
		float Softness;
		float Tolerance;
	};
	// The last light hangs lower than its filter is wide: half of a filter around the ground would lie below it.
	for (const Case& at : { Case{ 4.0f, 0.03f, 0.005f }, Case{ 1.0f, 0.03f, 0.005f }, Case{ 0.3f, 0.03f, 0.005f },
	                        Case{ 0.1f, 0.3f, 0.06f } })
	{
		for (const bool spot : { false, true })
		{
			CAPTURE(at.Height);
			CAPTURE(spot);
			ground.Clear();
			if (spot)
			{
				ground.Scene.SpotLights.push_back(
					MakeSpot(glm::vec3(-3.0f, at.Height, 0.5f), glm::vec3(1.0f, -at.Height / 3.0f, 0.0f)));
				ground.Scene.SpotLights[0].Light.ShadowSoftness = at.Softness;
			}
			else
			{
				ground.Scene.PointLights.push_back(MakeBulb(glm::vec3(0.5f, at.Height, 0.2f)));
				ground.Scene.PointLights[0].Light.ShadowSoftness = at.Softness;
			}
			const Image shadowed = ground.Render();
			CHECK(LargestDifference(shadowed, ground.RenderUnshadowed()) < at.Tolerance);
		}
	}
}

TEST_CASE("Renderer: PCSS penumbrae of a spot light grow with its source" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	// The size of the source, and how far down from it to the ground the plate hangs.
	for (const auto& [source, share] : { std::pair{ 0.15f, 0.5f }, std::pair{ 0.3f, 0.5f }, std::pair{ 0.1f, 0.25f } })
	{
		CAPTURE(source);
		CAPTURE(share);
		ground.Clear();
		ground.Add(
			PrimitiveMesh::Plane, Place(glm::vec3(-2.0f + 2.0f * share, 4.0f - 4.0f * share, 0.0f), 2.0f * share));
		ground.Scene.SpotLights.push_back(MakeSpot(glm::vec3(-2.0f, 4.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)));
		ground.Scene.SpotLights[0].Light.Filter = ShadowFilter::PCSS;
		ground.Scene.SpotLights[0].Light.SourceRadius = source;
		ground.Scene.Shadows.FilterSamples = 64;
		ground.Scene.Shadows.BlockerSamples = 64;
		// Half way down the penumbra on the ground is as large as the source; a quarter down three times as large.
		CheckPenumbra(ground, source * (1.0f - share) / share);
	}
}

TEST_CASE("Renderer: no light leaks into a shadow at the edge of a spot light's cone" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	// A plate across the whole cone, close to the light: nothing of the ground beside it (x > -2) is lit.
	const glm::vec3 light(-3.0f, 2.0f, 0.0f);
	const glm::vec3 direction = glm::normalize(glm::vec3(1.0f, -1.0f, 0.0f));
	ground.Add(
		PrimitiveMesh::Plane,
		glm::rotate(Facing(light + 0.3f * direction, direction), glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
	ground.Scene.SpotLights.push_back(MakeSpot(light, direction));
	SpotLightComponent& spot = ground.Scene.SpotLights[0].Light;
	spot.InnerConeAngle = 40.0f;
	spot.OuterConeAngle = 40.0f;
	spot.ShadowSoftness = 0.2f;
	spot.SourceRadius = 0.1f;
	const auto brightest = [](const Image& image) {
		float value = 0.0f;
		for (uint32_t y = 0; y < image.GetHeight(); ++y)
		{
			for (uint32_t x = GroundScene::PixelOf(-2.0f, 0.0f).x; x < image.GetWidth(); ++x)
			{
				value = std::max(value, image.GetPixel(x, y).g);
			}
		}
		return value;
	};
	CHECK(brightest(ground.RenderUnshadowed()) > 0.1f);
	for (const ShadowFilter filter : { ShadowFilter::PCF, ShadowFilter::PCSS })
	{
		CAPTURE(static_cast<int>(filter));
		spot.Filter = filter;
		CHECK(brightest(ground.Render()) == 0.0f);
	}
}

TEST_CASE("Renderer: the shadow budget goes to the lights that matter most" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	ground.Add(PrimitiveMesh::Cube, Place(glm::vec3(0.0f, 0.5f, 0.0f)));
	// A dim light, a bright one, and one without anything in reach; the camera is above the origin.
	ground.Scene.PointLights.push_back(MakeBulb(glm::vec3(-2.0f, 2.0f, 0.0f), 100.0f));
	ground.Scene.PointLights.push_back(MakeBulb(glm::vec3(2.0f, 2.0f, 0.0f), 900.0f));
	ground.Scene.PointLights.push_back(MakeBulb(glm::vec3(3.0f, 8.0f, 3.0f), 5000.0f));
	ground.Scene.PointLights[2].Light.Range = 0.5f;
	const auto render = [&](uint32_t budget) {
		ground.Scene.Shadows.MaxLocalLights = budget;
		return ground.Fixture.Render(ground.Scene, ground.View);
	};
	CHECK(render(8).ShadowedLocalLights == 2);
	const SceneRenderStats one = render(1);
	CHECK(one.ShadowedLocalLights == 1);
	CHECK(one.ShadowDraws > 0);
	const Image image = ReadBack(device, ground.Fixture.Target);
	const Image open = ground.RenderUnshadowed();
	// The bright light (on the right) casts towards -x; the dim one's shadow towards +x stays unshaded.
	CHECK(Visibility(image, open, -0.8f, 0.0f) < 0.5f);
	CHECK(Visibility(image, open, 0.8f, 0.0f) == 1.0f);
	CHECK(render(0).ShadowedLocalLights == 0);
	CHECK(render(0).ShadowDraws == 0);
	ground.Scene.PointLights[1].Light.CastShadows = false;
	CHECK(render(8).ShadowedLocalLights == 1);
}

TEST_CASE("Renderer: shadows do not pop when lights trade places in the budget" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	ground.Add(PrimitiveMesh::Cube, Place(glm::vec3(0.0f, 0.5f, 0.0f)));
	ground.Scene.PointLights.push_back(MakeBulb(glm::vec3(-2.0f, 2.0f, 0.0f), 100.0f));
	ground.Scene.PointLights.push_back(MakeBulb(glm::vec3(2.0f, 2.0f, 0.0f), 100.0f));
	ground.Scene.Shadows.MaxLocalLights = 1;
	const auto render = [&](float lead) {
		ground.Scene.PointLights[0].Light.Intensity = 100.0f * lead;
		return ground.Render();
	};
	// The left light a hair dimmer, level and a hair brighter than the right one: the picture hardly changes.
	const Image level = render(1.0f);
	CHECK(LargestDifference(render(0.999f), level) < 0.01f);
	CHECK(LargestDifference(render(1.001f), level) < 0.01f);
	// Clearly ahead, it casts its whole shadow (towards +x).
	const Image ahead = render(1.5f);
	CHECK(Visibility(ahead, ground.RenderUnshadowed(), 0.8f, 0.0f) < 0.75f);
}

TEST_CASE(
	"Renderer: scenes with other shadow settings take turns without making their maps again"
	* doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	ShadowPass pass(device, nullptr);
	CHECK(pass.GetMapCount() == 0);
	CHECK(pass.GetCascadeMaps() != nullptr);
	const ShadowMapRequirements fine{ .Cascades = 4, .CascadeResolution = 1024 };
	const ShadowMapRequirements coarse{ .Cascades = 2,
		                                .CascadeResolution = 512,
		                                .CascadeFormat = nvrhi::Format::D16,
		                                .LocalLayers = 1,
		                                .LocalResolution = 256 };
	REQUIRE(pass.Prepare(fine).HasValue());
	nvrhi::ITexture* fineMaps = pass.GetCascadeMaps();
	CHECK(fineMaps->getDesc().arraySize == 4);
	REQUIRE(pass.Prepare(coarse).HasValue());
	nvrhi::ITexture* coarseMaps = pass.GetCascadeMaps();
	nvrhi::ITexture* localMaps = pass.GetLocalMaps();
	CHECK(coarseMaps->getDesc().format == nvrhi::Format::D16);
	CHECK(pass.GetMapCount() == 3);
	REQUIRE(pass.Prepare(fine).HasValue());
	CHECK(pass.GetCascadeMaps() == fineMaps);
	CHECK(pass.GetLocalMaps()->getDesc().width == 1); // not needed: an empty texel
	REQUIRE(pass.Prepare(coarse).HasValue());
	CHECK(pass.GetCascadeMaps() == coarseMaps);
	CHECK(pass.GetLocalMaps() == localMaps);

	// More lights need more layers: the smaller array goes.
	ShadowMapRequirements more = coarse;
	more.LocalLayers = 7;
	REQUIRE(pass.Prepare(more).HasValue());
	CHECK(pass.GetLocalMaps()->getDesc().arraySize == 7);
	CHECK(pass.GetMapCount() == 3);
	// Settings that are no longer in use give their memory back.
	for (uint64_t i = 0; i <= ShadowPass::KeepUnused; ++i)
	{
		REQUIRE(pass.Prepare(fine).HasValue());
	}
	CHECK(pass.GetMapCount() == 1);
	CHECK(pass.GetCascadeMaps() == fineMaps);
}

TEST_CASE("Renderer: views with other shadow settings in one frame keep their shadows" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	GroundScene ground(device);
	ground.Add(PrimitiveMesh::Cube, Place(glm::vec3(-1.0f, 1.5f, 0.0f)));
	ground.AddSun(glm::vec3(1.0f, -1.0f, 0.0f));
	RenderScene coarse = ground.Scene;
	coarse.Shadows.Resolution = 1024;
	coarse.Shadows.CascadeCount = 1;
	coarse.Shadows.DepthFormat = ShadowDepthFormat::D16;
	coarse.PointLights.push_back(MakeBulb(glm::vec3(0.0f, 4.0f, 0.0f), 100.0f));
	RenderView second = ground.View;
	second.ViewId = ground.View.ViewId + 1;
	const nvrhi::TextureHandle target =
		CreateTarget(device, GroundScene::Pixels, GroundScene::Pixels, nvrhi::Format::RGBA16_FLOAT);
	const nvrhi::FramebufferHandle framebuffer =
		device.GetNvrhiDevice()->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(target));
	const auto renderSecond = [&] {
		REQUIRE(ground.Fixture.Renderer.Render(coarse, second, 1.0f, framebuffer).HasValue());
	};
	const Image alone = ground.Render();
	renderSecond();
	const Image secondAlone = ReadBack(device, target);
	CHECK(LargestDifference(alone, secondAlone) > 0.5f);
	// Without waiting for the GPU in between.
	for (int frame = 0; frame < 3; ++frame)
	{
		ground.Fixture.Render(ground.Scene, ground.View);
		renderSecond();
	}
	CHECK(LargestDifference(ReadBack(device, ground.Fixture.Target), alone) == 0.0f);
	CHECK(LargestDifference(ReadBack(device, target), secondAlone) == 0.0f);
}

TEST_CASE("Renderer: spot and point light shadows match their golden images" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	const auto populate = [](GroundScene& ground) {
		ground.Add(PrimitiveMesh::Sphere, Place(glm::vec3(1.2f, 0.7f, 0.0f), 1.2f));
		ground.Add(PrimitiveMesh::Cube, Place(glm::vec3(-1.5f, 0.5f, 1.2f)));
		ground.Add(
			PrimitiveMesh::Cube,
			glm::translate(glm::mat4(1.0f), glm::vec3(-1.0f, 0.75f, -1.6f))
				* glm::scale(glm::mat4(1.0f), glm::vec3(0.3f, 1.5f, 0.3f)));
	};
	GroundScene spot(device);
	populate(spot);
	spot.Scene.SpotLights.push_back(MakeSpot(glm::vec3(0.0f, 4.0f, 0.3f), glm::vec3(0.0f, -1.0f, 0.0f)));
	spot.Scene.SpotLights[0].Light.OuterConeAngle = 45.0f;
	spot.Scene.SpotLights[0].Light.InnerConeAngle = 35.0f;
	spot.Fixture.Render(spot.Scene, spot.View);
	CheckGoldenTexture(device, spot.Fixture.Target, "ShadowSpot");

	GroundScene point(device);
	populate(point);
	point.Scene.PointLights.push_back(MakeBulb(glm::vec3(0.0f, 2.0f, 0.0f), 200.0f));
	point.Scene.PointLights[0].Light.Filter = ShadowFilter::PCSS;
	point.Scene.PointLights[0].Light.SourceRadius = 0.15f;
	point.Fixture.Render(point.Scene, point.View);
	CheckGoldenTexture(device, point.Fixture.Target, "ShadowPoint");
}
