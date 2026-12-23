#include <doctest/doctest.h>

#include "Renderer/RenderFixture.h"
#include "TestSupport.h"
#include "TestUtils/Golden.h"
#include "TestUtils/GpuTest.h"

#include "Gambit/Renderer/EnvironmentMap.h"
#include "Gambit/Renderer/MeshFactory.h"
#include "Gambit/Renderer/RenderResources.h"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <vector>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// Exposure 1: the HDR scene color holds luminance as it is.
	const float UnitExposureEV100 = -std::log2(1.2f);

	// The environment whose radiance in direction d is d / 2 + 1 / 2: a sample names the direction it came from.
	AssetHandle AddDirectionEnvironment(RenderFixture& fixture)
	{
		const AssetHandle handle(0x6ffe);
		fixture.Project.Assets.RegisterBuiltinAsset(handle, AssetType::Environment, "Test/Directions", [] {
			const Image image = MakeEquirect(128, [](const glm::vec3& d) { return d * 0.5f + 0.5f; });
			Result<Ref<EnvironmentMap>> environment = EnvironmentMap::Create(image, { 64 });
			return environment ? Ref<Asset>(*environment) : Ref<Asset>();
		});
		return handle;
	}

	// The venice sunset of Projects/Shared, imported into the fixture's project.
	AssetHandle AddVeniceSunset(RenderFixture& fixture)
	{
		const std::filesystem::path source =
			GetTestAssetPath("../../Projects/Shared/Environments/venice_sunset_1k.hdr");
		std::filesystem::create_directories(fixture.Project.Directory.Resolve("Assets"));
		std::filesystem::copy_file(source, fixture.Project.Directory.Resolve("Assets/Venice.hdr"));
		fixture.Project.Assets.Scan();
		const AssetHandle handle = fixture.Project.Assets.GetHandle("Assets/Venice.hdr");
		REQUIRE(handle.IsValid());
		return handle;
	}

	// The HDR scene color at the middle of the view.
	glm::vec3 CenterLuminance(GraphicsDevice& device, const RenderFixture& fixture, const RenderView& view)
	{
		const ViewTargets* targets = fixture.Renderer.FindViewTargets(view.ViewId);
		REQUIRE(targets != nullptr);
		const Image color = ReadBack(device, targets->SceneColor);
		return glm::vec3(color.GetPixel(color.GetWidth() / 2, color.GetHeight() / 2));
	}

	RenderView MakeLookingAlong(const glm::vec3& direction, float fov)
	{
		CameraComponent camera;
		camera.VerticalFOV = fov;
		camera.ClearColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
		RenderView view = MakeView(glm::vec3(0.0f), direction, camera, 1.0f);
		view.ExposureEV100 = UnitExposureEV100;
		return view;
	}
}

TEST_CASE(
	"Renderer: the skybox shows the environment in the view's direction, turned by its yaw"
	* doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 33, 33);
	RenderScene scene;
	scene.Environment = { AddDirectionEnvironment(fixture), 2.0f };
	const auto seen = [&](const glm::vec3& direction) {
		const RenderView view = MakeLookingAlong(direction, 40.0f);
		fixture.Render(scene, view);
		// The radiance is twice (Intensity) the encoded direction.
		return CenterLuminance(device, fixture, view) - 1.0f;
	};
	const glm::vec3 oblique = glm::normalize(glm::vec3(0.5f, -0.4f, 0.7f));
	for (const glm::vec3& direction :
	     { glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), oblique })
	{
		CHECK(glm::distance(seen(direction), direction) < 0.02f);
	}
	// A positive yaw turns the sky counter-clockwise seen from above: what was at +X is now straight ahead (-Z).
	scene.Environment.Rotation = 90.0f;
	CHECK(glm::distance(seen({ 0.0f, 0.0f, -1.0f }), glm::vec3(1.0f, 0.0f, 0.0f)) < 0.02f);
	CHECK(glm::distance(seen({ -1.0f, 0.0f, 0.0f }), glm::vec3(0.0f, 0.0f, -1.0f)) < 0.02f);
	scene.Environment.Rotation = 0.0f;

	// Fully blurred it is the roughest level, whose values are nearer to the middle.
	scene.Environment.SkyboxBlur = 1.0f;
	const float blurred = glm::length(seen({ 0.0f, 0.0f, -1.0f }));
	CHECK(blurred < 0.8f);
	CHECK(blurred > 0.3f);
	scene.Environment.SkyboxBlur = 0.0f;

	// Hidden, the clear color shows.
	scene.Environment.SkyboxVisible = false;
	CHECK(seen({ 0.0f, 0.0f, -1.0f }) == glm::vec3(-1.0f));
}

TEST_CASE("Renderer: the skybox is drawn behind opaque surfaces and under blended ones" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 33, 33);
	MaterialData black;
	black.BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
	black.Metallic = 1.0f; // reflects (almost) nothing and scatters nothing
	RenderScene scene;
	scene.Environment = { AddDirectionEnvironment(fixture), 1.0f };
	const RenderView view = MakeLookingAlong({ 0.0f, 0.0f, -1.0f }, 40.0f);
	const AssetHandle quad = MeshFactory::GetHandle(PrimitiveMesh::Quad);
	scene.DrawItems = { MakeDraw(quad, Place(glm::vec3(0.0f, 0.0f, -3.0f)), { fixture.AddMaterial(black) }) };
	fixture.Render(scene, view);
	CHECK(CenterLuminance(device, fixture, view).b < 0.05f); // the sky behind has blue 0 here, the quad next to none
	CHECK(CenterLuminance(device, fixture, view).g < 0.1f);

	black.Alpha = AlphaMode::Blend;
	black.BaseColor.a = 0.5f;
	scene.DrawItems = { MakeDraw(quad, Place(glm::vec3(0.0f, 0.0f, -3.0f)), { fixture.AddMaterial(black) }) };
	fixture.Render(scene, view);
	const glm::vec3 through = CenterLuminance(device, fixture, view);
	CHECK(through.r == doctest::Approx(0.25f).epsilon(0.1)); // half of the sky's 0.5
}

TEST_CASE("Renderer: a white metal returns all of a white environment at every roughness" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 33, 33);
	RenderScene scene;
	scene.Environment = fixture.AmbientSky(1.0f);
	const RenderView view = MakeLookingAlong({ 0.0f, 0.0f, -1.0f }, 30.0f);
	for (const float roughness : { 0.05f, 0.25f, 0.5f, 0.75f, 1.0f })
	{
		CAPTURE(roughness);
		MaterialData material;
		material.BaseColor = glm::vec4(1.0f);
		material.Metallic = 1.0f;
		material.Roughness = roughness;
		scene.DrawItems = { MakeDraw(
			MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(glm::vec3(0.0f, 0.0f, -3.0f)),
			{ fixture.AddMaterial(material) }) };
		fixture.Render(scene, view);
		CHECK(CenterLuminance(device, fixture, view).r == doctest::Approx(1.0f).epsilon(0.01));
	}
}

TEST_CASE("Renderer: lights and a sky of the same energy light a surface the same" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 9, 9);
	// A sky of 1 cd/m^2 as directional lights: evenly spread over the hemisphere above the quad, each with the
	// illuminance (luminance times solid angle) of its share.
	constexpr uint32_t Renders = 16;
	constexpr uint32_t LightCount = Renders * SceneRenderer::MaxLights;
	constexpr float Pi = std::numbers::pi_v<float>;
	// The sum of thousands of renders of tiny values would be lost in half floats.
	constexpr float Scale = 100.0f;
	std::vector<RenderScene> skies(Renders);
	for (RenderScene& sky : skies)
	{
		sky.Shadows.Enabled = false; // a lone quad: hundreds of renders of empty maps
	}
	for (uint32_t index = 0; index < LightCount; ++index)
	{
		const float height = (static_cast<float>(index) + 0.5f) / static_cast<float>(LightCount);
		const float radius = std::sqrt(1.0f - height * height);
		const float angle = Pi * (1.0f + std::sqrt(5.0f)) * static_cast<float>(index);
		const glm::vec3 from(radius * std::cos(angle), radius * std::sin(angle), height);
		skies[index % Renders].DirectionalLights.push_back(
			MakeSun(-from, 2.0f * Pi / static_cast<float>(LightCount) * Scale));
	}

	struct Surface
	{
		const char* Name;
		glm::vec3 Color;
		float Metallic;
		bool White; // returns all light
	};
	const std::array surfaces = {
		Surface{ "white metal", glm::vec3(1.0f), 1.0f, true },
		Surface{ "white plastic", glm::vec3(1.0f), 0.0f, true },
		Surface{ "gold", glm::vec3(1.0f, 0.77f, 0.34f), 1.0f, false },
		Surface{ "half metal", glm::vec3(0.9f, 0.5f, 0.2f), 0.5f, false },
	};
	CameraComponent camera;
	camera.VerticalFOV = 1.0f;
	camera.ClearColor = glm::vec4(0.0f);
	for (const float facing : { 1.0f, 0.4f }) // the cosine between the view and the surface's normal
	{
		RenderView view =
			MakeView(3.0f * glm::vec3(std::sqrt(1.0f - facing * facing), 0.0f, facing), glm::vec3(0.0f), camera, 1.0f);
		view.ExposureEV100 = UnitExposureEV100;
		for (const Surface& surface : surfaces)
		{
			for (const float roughness : { 0.4f, 0.7f, 1.0f })
			{
				CAPTURE(surface.Name);
				CAPTURE(roughness);
				CAPTURE(facing);
				MaterialData material;
				material.BaseColor = glm::vec4(surface.Color, 1.0f);
				material.Metallic = surface.Metallic;
				material.Roughness = roughness;
				const RenderDrawItem quad = MakeDraw(
					MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(glm::vec3(0.0f)),
					{ fixture.AddMaterial(material) });

				RenderScene ambient;
				ambient.Environment = fixture.AmbientSky(1.0f);
				ambient.DrawItems = { quad };
				fixture.Render(ambient, view);
				const glm::vec3 underSky = CenterLuminance(device, fixture, view);

				glm::vec3 underLights(0.0f);
				for (RenderScene& sky : skies)
				{
					sky.DrawItems = { quad };
					fixture.Render(sky, view);
					underLights += CenterLuminance(device, fixture, view) / Scale;
				}
				CHECK(glm::distance(underLights, underSky) < 0.02f);
				if (surface.White)
				{
					CHECK(underSky.r == doctest::Approx(1.0f).epsilon(0.01));
					CHECK(underLights.r == doctest::Approx(1.0f).epsilon(0.015));
				}
			}
		}
	}
}

TEST_CASE("Renderer: a mirror shows what the skybox shows in the reflected direction" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 33, 33);
	MaterialData mirror;
	mirror.BaseColor = glm::vec4(1.0f);
	mirror.Metallic = 1.0f;
	mirror.Roughness = 0.0f;
	const AssetHandle material = fixture.AddMaterial(mirror);
	RenderScene scene;
	scene.Environment = { AddDirectionEnvironment(fixture), 1.0f };
	const glm::vec3 normal = glm::normalize(glm::vec3(0.2f, 0.5f, 1.0f));
	const glm::quat turn = glm::quat(glm::vec3(0.0f, 0.0f, 1.0f), normal);
	const glm::vec3 looking(0.0f, 0.0f, -1.0f);
	for (const float rotation : { 0.0f, 90.0f, -160.0f })
	{
		CAPTURE(rotation);
		scene.Environment.Rotation = rotation;
		scene.DrawItems = { MakeDraw(
			MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(looking * 3.0f, 3.0f, turn), { material }) };
		const RenderView at = MakeLookingAlong(looking, 10.0f);
		fixture.Render(scene, at);
		const glm::vec3 reflected = CenterLuminance(device, fixture, at);
		scene.DrawItems.clear();
		const RenderView along = MakeLookingAlong(glm::reflect(looking, normal), 10.0f);
		fixture.Render(scene, along);
		CHECK(glm::distance(reflected, CenterLuminance(device, fixture, along)) < 0.02f);
	}
}

TEST_CASE("Renderer: a scene whose environment is missing or deleted is lit by the sky" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 17, 17);
	ScopedLogCapture log;
	const RenderView view = MakeLookingAlong({ 0.0f, 0.3f, -1.0f }, 30.0f);
	RenderScene scene;
	const auto background = [&](AssetHandle map) {
		scene.Environment = { map, 1.0f };
		fixture.Render(scene, view);
		return CenterLuminance(device, fixture, view);
	};
	const glm::vec3 sky = background(EnvironmentMap::SkyHandle);
	CHECK(sky.b > 0.5f);
	CHECK(background(AssetHandle(0x123456)) == sky);
	CHECK(log.Contains(LogLevel::Error, "there is no such asset"));
	CHECK(background(AssetHandle{}) == glm::vec3(0.0f, 0.0f, 0.0f)); // none is not missing

	// A file that is replaced, damaged and deleted while the renderer uses it.
	const auto write = [&](const glm::vec3& color) {
		fixture.Project.Directory.WriteFile(
			"Assets/Env.hdr", EncodeRadiance(MakeEquirect(8, [&](const glm::vec3&) { return color; })));
	};
	write(glm::vec3(1.0f, 0.0f, 0.0f));
	fixture.Project.Assets.Scan();
	const AssetHandle handle = fixture.Project.Assets.GetHandle("Assets/Env.hdr");
	REQUIRE(handle.IsValid());
	REQUIRE(fixture.Project.Assets.SetImportSettings(handle, Json::parse(R"({"CubeSize": 16})")).HasValue());
	CHECK(glm::distance(background(handle), glm::vec3(1.0f, 0.0f, 0.0f)) < 0.01f);
	write(glm::vec3(0.0f, 2.0f, 0.0f));
	REQUIRE(fixture.Project.Assets.ReloadAsset(handle).HasValue());
	CHECK(glm::distance(background(handle), glm::vec3(0.0f, 2.0f, 0.0f)) < 0.02f);
	fixture.Project.Directory.WriteFile("Assets/Env.hdr", "#?RADIANCE\nnonsense");
	CHECK_FALSE(fixture.Project.Assets.ReloadAsset(handle).HasValue());
	fixture.Render(scene, view); // whatever it shows, it renders
	std::filesystem::remove(fixture.Project.Directory.Resolve("Assets/Env.hdr"));
	fixture.Project.Assets.Scan();
	CHECK_FALSE(fixture.Project.Assets.ReloadAsset(handle).HasValue());
	fixture.Render(scene, view);
}

TEST_CASE("Renderer: the highlight of the sun is white at every exposure" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 33, 33);
	MaterialData chrome;
	chrome.BaseColor = glm::vec4(0.9f, 0.9f, 0.9f, 1.0f);
	chrome.Metallic = 1.0f;
	chrome.Roughness = 0.0f;
	RenderScene scene;
	scene.Environment = { EnvironmentMap::SkyHandle };
	scene.DirectionalLights.push_back(MakeSun({ 0.0f, 0.0f, -1.0f }, 100000.0f));
	scene.DrawItems = { MakeDraw(
		MeshFactory::GetHandle(PrimitiveMesh::Sphere), Place({ 0.0f, 0.0f, -3.0f }), { fixture.AddMaterial(chrome) }) };
	RenderView view = MakeLookingAlong({ 0.0f, 0.0f, -1.0f }, 20.0f);
	view.Post.emplace();
	for (const float exposure : { 15.0f, 8.0f, 0.0f })
	{
		CAPTURE(exposure);
		view.ExposureEV100 = exposure;
		fixture.Render(scene, view);
		const glm::vec3 highlight = CenterLuminance(device, fixture, view);
		CHECK(highlight.r > 1000.0f);
		CHECK(highlight.r <= 65504.0f); // an infinite pixel would spread through the post chain
		CHECK(ReadBack(device, fixture.Target).GetPixel(16, 16) == glm::vec4(1.0f));
	}
}

TEST_CASE("Renderer: ambient occlusion dims the environment's light" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 33, 33);
	MaterialData material;
	material.Roughness = 1.0f;
	material.BaseColor = glm::vec4(1.0f);
	Image half(1, 1, ImageFormat::RGBA8);
	half.SetPixel(0, 0, glm::vec4(64.0f / 255.0f, 0.0f, 0.0f, 1.0f));
	TextureImportSettings linear;
	linear.Srgb = false;
	material.OcclusionTexture = fixture.AddTexture(half, linear);
	RenderScene scene;
	scene.Environment = fixture.AmbientSky(1.0f);
	scene.DrawItems = { MakeDraw(
		MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(glm::vec3(0.0f, 0.0f, -3.0f)),
		{ fixture.AddMaterial(material) }) };
	const RenderView view = MakeLookingAlong({ 0.0f, 0.0f, -1.0f }, 30.0f);
	fixture.Render(scene, view);
	// In a white furnace a white surface returns 1; a quarter of it is visible.
	CHECK(CenterLuminance(device, fixture, view).r == doctest::Approx(64.0f / 255.0f).epsilon(0.02));
}

TEST_CASE("Renderer: spheres lit only by a captured environment match their golden image" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, 320, 192);
	RenderScene scene;
	scene.Environment = { AddVeniceSunset(fixture), 0.3f };
	// What a scene load pays once per environment: decoding the file (with the irradiance) and baking.
	const auto start = std::chrono::steady_clock::now();
	REQUIRE(fixture.Project.Assets.GetAsset<EnvironmentMap>(scene.Environment.Map) != nullptr);
	const auto decoded = std::chrono::steady_clock::now();
	REQUIRE(fixture.Renderer.GetResources().GetEnvironment(scene.Environment.Map) != nullptr);
	device.WaitIdle();
	const std::chrono::duration<double, std::milli> load = decoded - start;
	const std::chrono::duration<double, std::milli> bake = std::chrono::steady_clock::now() - decoded;
	MESSAGE("venice_sunset_1k: loaded in ", load.count(), " ms, baked (512 cube) in ", bake.count(), " ms");
	// Top: a gold metal, bottom: a red dielectric; roughness grows to the right.
	const AssetHandle sphere = MeshFactory::GetHandle(PrimitiveMesh::Sphere);
	for (int row = 0; row < 2; ++row)
	{
		for (int column = 0; column < 5; ++column)
		{
			MaterialData material;
			material.BaseColor = row == 0 ? glm::vec4(1.0f, 0.77f, 0.34f, 1.0f) : glm::vec4(0.6f, 0.05f, 0.05f, 1.0f);
			material.Metallic = row == 0 ? 1.0f : 0.0f;
			material.Roughness = static_cast<float>(column) / 4.0f;
			const glm::vec3 position(1.05f * static_cast<float>(column - 2), 0.55f - 1.1f * static_cast<float>(row), 0);
			scene.DrawItems.push_back(MakeDraw(sphere, Place(position), { fixture.AddMaterial(material) }));
		}
	}
	CameraComponent camera;
	camera.VerticalFOV = 30.0f;
	RenderView view = MakeView({ 0.0f, 0.0f, 6.5f }, glm::vec3(0.0f), camera, fixture.GetAspectRatio());
	view.ExposureEV100 = UnitExposureEV100;
	fixture.Render(scene, view);
	CheckGoldenTexture(device, fixture.Target, "RendererIblSpheres");

	// The sky of the same environment, turned, sharp and blurred.
	scene.DrawItems.clear();
	scene.Environment.Rotation = 120.0f;
	fixture.Render(scene, view);
	CheckGoldenTexture(device, fixture.Target, "RendererSkyboxRotated");
	scene.Environment.SkyboxBlur = 0.4f;
	fixture.Render(scene, view);
	CheckGoldenTexture(device, fixture.Target, "RendererSkyboxBlurred");
}
