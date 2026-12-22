#include <doctest/doctest.h>

#include "Reflection/ReflectionTestTypes.h"
#include "Renderer/RendererTestSupport.h"

#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/Systems/TransformSystem.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Renderer/DebugDraw.h"
#include "Gambit/Renderer/EnvironmentMap.h"
#include "Gambit/Renderer/MeshFactory.h"
#include "Gambit/Renderer/RenderScene.h"
#include "Gambit/Renderer/RenderView.h"
#include "Gambit/Renderer/SceneRenderer.h"
#include "Gambit/Renderer/Systems/RenderExtractionSystem.h"
#include "Gambit/Serialization/SceneSerializer.h"

#include <algorithm>
#include <array>
#include <numbers>
#include <string>
#include <vector>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr TimeStep Tick60(1.0f / 60.0f);

	// A world with the transform and render extraction systems.
	struct ExtractionWorld
	{
		EngineTypes Types;
		World Scene{ Types.Registry };
		RenderExtractionSystem* Extraction = nullptr;

		ExtractionWorld()
		{
			REQUIRE(Scene.GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
			auto extraction = CreateScope<RenderExtractionSystem>();
			Extraction = extraction.get();
			REQUIRE(Scene.GetScheduler().AddSystem(std::move(extraction)).HasValue());
		}

		Entity Add(std::string_view name, const glm::vec3& translation)
		{
			Entity entity = Scene.CreateEntity(name);
			entity.AddComponent<TransformComponent>().Translation = translation;
			return entity;
		}
	};
}

TEST_CASE("Renderer: extraction copies cameras, lights and mesh renderers with two ticks of transforms")
{
	ExtractionWorld world;
	CHECK(RenderExtractionSystem::Find(world.Scene) == world.Extraction);
	Entity mover = world.Add("Mover", glm::vec3(0.0f));
	MeshRendererComponent renderer;
	renderer.Mesh = MeshFactory::GetHandle(PrimitiveMesh::Cube);
	renderer.MaterialOverrides = { UUID(0x77) };
	renderer.CastShadows = false;
	mover.AddComponent<MeshRendererComponent>(renderer);
	Entity hidden = world.Add("Hidden", glm::vec3(0.0f));
	hidden.AddComponent<MeshRendererComponent>(renderer).Visible = false;
	Entity empty = world.Add("Empty", glm::vec3(0.0f));
	empty.AddComponent<MeshRendererComponent>(); // no mesh: nothing to draw
	Entity disabled = world.Add("Disabled", glm::vec3(0.0f));
	disabled.AddComponent<MeshRendererComponent>(renderer);
	world.Scene.SetEnabled(disabled, false);
	Entity camera = world.Add("Camera", glm::vec3(0.0f, 1.0f, 5.0f));
	camera.AddComponent<CameraComponent>();
	world.Add("Sun", glm::vec3(0.0f)).AddComponent<DirectionalLightComponent>();
	world.Add("Bulb", glm::vec3(1.0f)).AddComponent<PointLightComponent>();
	world.Add("Spot", glm::vec3(2.0f)).AddComponent<SpotLightComponent>();

	world.Scene.Tick(Tick60);
	const RenderScene& scene = world.Extraction->GetRenderScene();
	CHECK(scene.Tick == 1);
	REQUIRE(scene.DrawItems.size() == 1);
	const RenderDrawItem& item = scene.DrawItems[0];
	CHECK(item.Entity == mover.GetUUID());
	CHECK(item.Mesh == renderer.Mesh);
	CHECK(item.MaterialOverrides == renderer.MaterialOverrides);
	CHECK_FALSE(item.CastShadows);
	// Seen for the first time: it has not moved yet.
	CHECK(item.Transform.Previous == item.Transform.Current);
	REQUIRE(scene.Cameras.size() == 1);
	CHECK(glm::vec3(scene.Cameras[0].Transform.Current[3]) == glm::vec3(0.0f, 1.0f, 5.0f));
	CHECK(scene.DirectionalLights.size() == 1);
	CHECK(scene.PointLights.size() == 1);
	CHECK(scene.SpotLights.size() == 1);

	// The next tick knows where it was.
	mover.GetComponent<TransformComponent>().Translation = glm::vec3(4.0f, 0.0f, 0.0f);
	world.Scene.Tick(Tick60);
	const RenderTransform& moved = scene.DrawItems[0].Transform;
	CHECK(glm::vec3(moved.Previous[3]) == glm::vec3(0.0f));
	CHECK(glm::vec3(moved.Current[3]) == glm::vec3(4.0f, 0.0f, 0.0f));
	CHECK(glm::vec3(moved.Interpolate(0.25f)[3]) == glm::vec3(1.0f, 0.0f, 0.0f));

	// Edit-mode ticks extract too (the editor shows the scene without simulating it).
	mover.GetComponent<TransformComponent>().Translation = glm::vec3(6.0f, 0.0f, 0.0f);
	world.Scene.Tick(Tick60, SimulationMode::Edit);
	CHECK(glm::vec3(scene.DrawItems[0].Transform.Current[3]) == glm::vec3(6.0f, 0.0f, 0.0f));
	CHECK(scene.Tick == 2);
}

TEST_CASE("Renderer: extraction records the simulated time, which views interpolate")
{
	ExtractionWorld world;
	world.Scene.Tick(TimeStep(0.5f));
	const RenderScene& scene = world.Extraction->GetRenderScene();
	CHECK(scene.Time == 0.5);
	CHECK(scene.PreviousTime == 0.5); // the first extraction has no history
	world.Scene.Tick(TimeStep(0.5f));
	CHECK(scene.PreviousTime == 0.5);
	CHECK(scene.Time == 1.0);
	CHECK(scene.GetTime(0.0f) == 0.5);
	CHECK(scene.GetTime(0.25f) == 0.625);
	CHECK(scene.GetTime(1.0f) == 1.0);
	CHECK(scene.GetTime(-1.0f) == 0.5);
	// Edit-mode ticks do not advance the simulated time: shaders hold still.
	world.Scene.Tick(TimeStep(0.5f), SimulationMode::Edit);
	CHECK(scene.GetTime(0.0f) == 1.0);
	CHECK(scene.GetTime(1.0f) == 1.0);
}

TEST_CASE("Renderer: extraction history can be cut for a teleport or a scene reload")
{
	ExtractionWorld world;
	Entity jumper = world.Add("Jumper", glm::vec3(0.0f));
	jumper.AddComponent<MeshRendererComponent>().Mesh = MeshFactory::GetHandle(PrimitiveMesh::Cube);
	Entity walker = world.Add("Walker", glm::vec3(0.0f));
	walker.AddComponent<MeshRendererComponent>().Mesh = MeshFactory::GetHandle(PrimitiveMesh::Cube);
	world.Scene.Tick(Tick60);
	const RenderScene& scene = world.Extraction->GetRenderScene();
	const auto previousOf = [&](Entity entity) {
		const auto item = std::ranges::find(scene.DrawItems, entity.GetUUID(), &RenderDrawItem::Entity);
		REQUIRE(item != scene.DrawItems.end());
		return glm::vec3(item->Transform.Previous[3]);
	};

	// Snap: the teleported entity shows up at its new place, the other one still moves.
	jumper.GetComponent<TransformComponent>().Translation = glm::vec3(100.0f, 0.0f, 0.0f);
	walker.GetComponent<TransformComponent>().Translation = glm::vec3(1.0f, 0.0f, 0.0f);
	world.Extraction->Snap(jumper.GetUUID());
	world.Scene.Tick(Tick60);
	CHECK(previousOf(jumper) == glm::vec3(100.0f, 0.0f, 0.0f));
	CHECK(previousOf(walker) == glm::vec3(0.0f));

	// ResetHistory: nothing moves at the next extraction, the time included.
	walker.GetComponent<TransformComponent>().Translation = glm::vec3(2.0f, 0.0f, 0.0f);
	world.Extraction->ResetHistory();
	world.Scene.Tick(Tick60);
	CHECK(previousOf(walker) == glm::vec3(2.0f, 0.0f, 0.0f));
	CHECK(scene.PreviousTime == scene.Time);
}

TEST_CASE("Renderer: extracted lists are ordered by entity UUID")
{
	ExtractionWorld world;
	std::vector<UUID> created;
	for (int index = 0; index < 8; ++index)
	{
		Entity entity = world.Scene.CreateEntityWithUUID(UUID(100 - static_cast<uint64_t>(index) * 7));
		entity.AddComponent<TransformComponent>();
		entity.AddComponent<MeshRendererComponent>().Mesh = MeshFactory::GetHandle(PrimitiveMesh::Sphere);
		entity.AddComponent<PointLightComponent>();
		entity.AddComponent<CameraComponent>().Primary = index % 3 == 0;
		created.push_back(entity.GetUUID());
	}
	world.Scene.Tick(Tick60);
	const RenderScene& scene = world.Extraction->GetRenderScene();
	std::ranges::sort(created);
	std::vector<UUID> drawn;
	for (const RenderDrawItem& item : scene.DrawItems)
	{
		drawn.push_back(item.Entity);
	}
	CHECK(drawn == created);
	CHECK(std::ranges::is_sorted(scene.PointLights, {}, &RenderPointLight::Entity));
	CHECK(std::ranges::is_sorted(scene.Cameras, {}, &RenderCamera::Entity));
	// The primary camera with the smallest UUID wins: index 6 has UUID 58, index 3 has 79, index 0 has 100.
	REQUIRE(scene.FindPrimaryCamera() != nullptr);
	CHECK(scene.FindPrimaryCamera()->Entity == UUID(58));

	RenderScene noPrimary;
	noPrimary.Cameras.push_back({ UUID(1), {}, CameraComponent{ .Primary = false } });
	CHECK(noPrimary.FindPrimaryCamera() == nullptr);
}

TEST_CASE("Renderer: transforms interpolate translation, rotation and scale between ticks")
{
	RenderTransform transform;
	transform.Previous = ComposeTransform(glm::vec3(0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(1.0f));
	// A rotation of 180 + 90 degrees about Y: the shorter arc is -90 degrees.
	const glm::quat end = glm::angleAxis(glm::radians(270.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	transform.Current = ComposeTransform(glm::vec3(2.0f, 4.0f, -6.0f), end, glm::vec3(3.0f));

	CHECK(NearlyEqual(transform.Interpolate(0.0f), transform.Previous));
	CHECK(transform.Interpolate(1.0f) == transform.Current);
	CHECK(transform.Interpolate(2.0f) == transform.Current); // never extrapolates
	const glm::mat4 half = transform.Interpolate(0.5f);
	glm::vec3 translation;
	glm::quat rotation;
	glm::vec3 scale;
	REQUIRE(DecomposeTransform(half, translation, rotation, scale));
	CHECK(NearlyEqual(translation, glm::vec3(1.0f, 2.0f, -3.0f)));
	CHECK(NearlyEqual(scale, glm::vec3(2.0f)));
	const glm::quat expected = glm::angleAxis(glm::radians(-45.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	CHECK(std::abs(glm::dot(rotation, expected)) > 1.0f - 1e-5f);

	// Matrices that are no TRS (a projection, singular) snap to the current one.
	RenderTransform singular;
	singular.Previous = glm::mat4(0.0f);
	singular.Current = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f));
	CHECK(singular.Interpolate(0.5f) == singular.Current);
}

TEST_CASE("Renderer: projections use reversed depth and +Y up")
{
	CameraComponent camera;
	camera.VerticalFOV = 90.0f;
	camera.Near = 0.5f;
	camera.Far = 50.0f;
	const glm::mat4 projection = MakeProjection(camera, 2.0f);
	const auto project = [&](const glm::vec3& point) {
		const glm::vec4 clip = projection * glm::vec4(point, 1.0f);
		return glm::vec3(clip) / clip.w;
	};
	CHECK(project(glm::vec3(0.0f, 0.0f, -0.5f)).z == doctest::Approx(1.0f));
	CHECK(project(glm::vec3(0.0f, 0.0f, -50.0f)).z == doctest::Approx(0.0f).epsilon(1e-6));
	CHECK(project(glm::vec3(0.0f, 1.0f, -1.0f)).y == doctest::Approx(1.0f)); // top edge at 45 degrees
	CHECK(project(glm::vec3(2.0f, 0.0f, -1.0f)).x == doctest::Approx(1.0f)); // aspect 2
	CHECK(project(glm::vec3(0.0f, 0.0f, -10.0f)).z > project(glm::vec3(0.0f, 0.0f, -20.0f)).z);

	camera.Projection = ProjectionType::Orthographic;
	camera.OrthoSize = 4.0f;
	const glm::mat4 ortho = MakeProjection(camera, 0.5f);
	CHECK((ortho * glm::vec4(0.0f, 2.0f, -1.0f, 1.0f)).y == doctest::Approx(1.0f));
	CHECK((ortho * glm::vec4(1.0f, 0.0f, -1.0f, 1.0f)).x == doctest::Approx(1.0f));
	CHECK((ortho * glm::vec4(0.0f, 0.0f, -0.5f, 1.0f)).z == doctest::Approx(1.0f));
	CHECK((ortho * glm::vec4(0.0f, 0.0f, -50.0f, 1.0f)).z == doctest::Approx(0.0f).epsilon(1e-6));

	// Broken values stay usable: no NaN for a zero aspect ratio or inverted planes.
	CameraComponent broken;
	broken.Near = 0.0f;
	broken.Far = -1.0f;
	const glm::mat4 sane = MakeProjection(broken, 0.0f);
	for (int column = 0; column < 4; ++column)
	{
		CHECK(glm::all(glm::equal(sane[column], sane[column]))); // no NaN
	}

	CHECK(ExposureFromEV100(0.0f) == doctest::Approx(1.0f / 1.2f));
	CHECK(ExposureFromEV100(15.0f) == doctest::Approx(1.0f / (1.2f * 32768.0f)));

	RenderCamera sceneCamera;
	sceneCamera.Entity = UUID(0xCA);
	sceneCamera.Transform.Previous = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 10.0f));
	sceneCamera.Transform.Current = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 20.0f));
	sceneCamera.Camera.ClearColor = glm::vec4(0.25f);
	const RenderView view = RenderView::FromCamera(sceneCamera, 0.5f, 1.5f);
	CHECK(NearlyEqual(view.GetPosition(), glm::vec3(0.0f, 0.0f, 15.0f)));
	CHECK(view.ClearColor == glm::vec4(0.25f));
	CHECK(NearlyEqual(view.Projection, MakeProjection(sceneCamera.Camera, 1.5f)));
	CHECK(view.ViewId == 0xCA); // each camera is a view of its own
}

TEST_CASE("Renderer: lights are packed in physical units, culled by range and capped")
{
	RenderScene scene;
	RenderDirectionalLight sun;
	sun.Light.Color = glm::vec3(1.0f, 0.5f, 0.25f);
	sun.Light.Illuminance = 1000.0f;
	// Rotated to shine straight down (-Z turned to -Y).
	sun.Transform.Current = sun.Transform.Previous =
		glm::mat4_cast(glm::angleAxis(glm::radians(-90.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
	scene.DirectionalLights.push_back(sun);
	RenderPointLight bulb;
	bulb.Light.Intensity = 4.0f * std::numbers::pi_v<float> * 100.0f; // 100 candela
	bulb.Light.Range = 5.0f;
	bulb.Transform.Current = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -10.0f));
	bulb.Transform.Previous = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -20.0f));
	scene.PointLights.push_back(bulb);
	RenderPointLight farAway = bulb;
	farAway.Transform.Current = farAway.Transform.Previous =
		glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 100.0f)); // behind the camera
	scene.PointLights.push_back(farAway);
	RenderSpotLight spot;
	spot.Light.InnerConeAngle = 40.0f; // larger than the outer angle: clamped to it
	spot.Light.OuterConeAngle = 30.0f;
	spot.Light.Range = 0.0f; // unlimited: never culled
	scene.SpotLights.push_back(spot);

	const glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 100.0f, 0.1f);
	const Frustum frustum = Frustum::FromViewProjection(projection);
	const PackedLights packed = SceneRenderer::PackLights(scene, 0.5f, 0.5f, &frustum);
	REQUIRE(packed.Lights.size() == 3);
	CHECK(packed.Culled == 1);
	CHECK(packed.Dropped == 0);

	// Directional lights come first: lux times exposure.
	const Gpu::Light& directional = packed.Lights[0];
	CHECK(directional.PositionType.w == static_cast<float>(Gpu::LightType::Directional));
	CHECK(NearlyEqual(glm::vec3(directional.DirectionRange), glm::vec3(0.0f, -1.0f, 0.0f), 1e-5f));
	CHECK(NearlyEqual(glm::vec3(directional.Color), glm::vec3(500.0f, 250.0f, 125.0f)));
	// Then spot lights; the cone's cosines with the inner angle clamped to the outer one.
	const Gpu::Light& spotLight = packed.Lights[1];
	CHECK(spotLight.PositionType.w == static_cast<float>(Gpu::LightType::Spot));
	CHECK(spotLight.Spot.x == doctest::Approx(std::cos(glm::radians(30.0f))));
	CHECK(spotLight.Spot.y == doctest::Approx(1.0f / 1e-4f));
	CHECK(spotLight.DirectionRange.w == 0.0f);
	// Then point lights: lumens / 4 pi = candela, at the interpolated position.
	const Gpu::Light& point = packed.Lights[2];
	CHECK(point.PositionType.w == static_cast<float>(Gpu::LightType::Point));
	CHECK(NearlyEqual(glm::vec3(point.PositionType), glm::vec3(0.0f, 0.0f, -15.0f)));
	CHECK(point.Color.r == doctest::Approx(50.0f));
	CHECK(point.DirectionRange.w == 5.0f);

	// How well within the view the lights that cast shadows are: the spot light has no range and always counts in full,
	// the point light is in view. Half way out of it, it counts half; as it leaves, not at all.
	REQUIRE(packed.LocalCasters.size() == 2);
	CHECK(packed.LocalCasters[0].Presence == 1.0f);
	CHECK(packed.LocalCasters[1].Presence == 1.0f);
	RenderScene leaving;
	leaving.PointLights.push_back(bulb);
	for (const float behind : { 2.5f, 4.99f })
	{
		glm::mat4& current = leaving.PointLights[0].Transform.Current;
		current = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -0.1f + behind)); // the near plane is at 0.1
		const PackedLights at = SceneRenderer::PackLights(leaving, 1.0f, 1.0f, &frustum);
		REQUIRE(at.LocalCasters.size() == 1);
		CHECK(at.LocalCasters[0].Presence == doctest::Approx(1.0f - behind / 5.0f).epsilon(0.01));
	}

	// Without a frustum nothing is culled; beyond MaxLights lights are dropped.
	RenderScene crowded;
	crowded.PointLights.assign(SceneRenderer::MaxLights + 3, bulb);
	const PackedLights capped = SceneRenderer::PackLights(crowded, 1.0f, 1.0f, nullptr);
	CHECK(capped.Lights.size() == SceneRenderer::MaxLights);
	CHECK(capped.Dropped == 3);
	CHECK(capped.Culled == 0);
}

TEST_CASE("Renderer: the debug draw list stores shapes as lines that live for their duration")
{
	DebugDrawList list;
	list.DrawLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
	CHECK(list.GetLineCount() == 1);
	list.DrawBox(
		glm::vec3(0.0f), glm::vec3(1.0f, 2.0f, 3.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec4(1.0f), 1.0f);
	CHECK(list.GetLineCount() == 13);
	list.DrawSphere(glm::vec3(0.0f), 2.0f, glm::vec4(1.0f), 0.5f, false, 16);
	CHECK(list.GetLineCount() == 13 + 48);
	for (size_t index = 13; index < list.GetLineCount(); ++index)
	{
		const DebugLine& line = list.GetLines()[index];
		CHECK(glm::length(line.Start) == doctest::Approx(2.0f));
		CHECK_FALSE(line.DepthTested);
	}
	list.DrawAABB(AABB{}, glm::vec4(1.0f)); // empty: nothing
	list.DrawAxes(glm::mat4(1.0f), 2.0f);
	CHECK(list.GetLineCount() == 13 + 48 + 3);
	CHECK(list.GetLines().back().End == glm::vec3(0.0f, 0.0f, 2.0f));
	list.DrawCircle(glm::vec3(0.0f), glm::vec3(0.0f), 1.0f, glm::vec4(1.0f)); // no normal: nothing
	list.DrawFrustum(glm::perspectiveRH_ZO(1.0f, 1.0f, 1.0f, 10.0f), glm::vec4(1.0f));
	CHECK(list.GetLineCount() == 13 + 48 + 3 + 12);

	// Lines of duration 0 last until the next Advance; others until their time is over.
	list.Advance(0.25f);
	CHECK(list.GetLineCount() == 12 + 48);
	list.Advance(0.5f);
	CHECK(list.GetLineCount() == 12);
	list.Advance(0.25f);
	CHECK(list.IsEmpty());
}

TEST_CASE("Renderer: the debug draw list drops lines beyond its cap" * doctest::test_suite("slow"))
{
	// A runaway loop cannot exhaust memory.
	DebugDrawList full;
	for (size_t index = 0; index < DebugDrawList::MaxLines + 5; ++index)
	{
		full.DrawLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
	}
	CHECK(full.GetLineCount() == DebugDrawList::MaxLines);
	CHECK(full.GetDroppedLineCount() == 5);
	full.Clear();
	CHECK(full.IsEmpty());
	CHECK(full.GetDroppedLineCount() == 0);
}

TEST_CASE("Renderer: extraction hands the debug lines to the render scene")
{
	ExtractionWorld world;
	DebugDrawList& debug = world.Extraction->GetDebugDraw();
	debug.DrawLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));        // one tick
	debug.DrawLine(glm::vec3(0.0f), glm::vec3(2.0f), glm::vec4(1.0f), 0.04f); // three ticks at 60 Hz
	world.Scene.Tick(Tick60);
	CHECK(world.Extraction->GetRenderScene().DebugLines.size() == 2);
	world.Scene.Tick(Tick60);
	CHECK(world.Extraction->GetRenderScene().DebugLines.size() == 1);
	world.Scene.Tick(Tick60);
	world.Scene.Tick(Tick60);
	CHECK(world.Extraction->GetRenderScene().DebugLines.empty());
}

TEST_CASE("Renderer: extraction resolves the scene's environment")
{
	ExtractionWorld world;
	const auto extracted = [&]() {
		world.Scene.Tick(Tick60);
		return world.Extraction->GetRenderScene().Environment;
	};
	// Nothing names one: there is none.
	CHECK_FALSE(extracted().Map.IsValid());
	RenderingSettings rendering;
	rendering.Environment = AssetHandle(0xd0);
	world.Extraction->SetRenderingSettings(rendering);
	CHECK(extracted().Map == AssetHandle(0xd0));

	// The component of the smallest UUID wins, whatever the order of creation.
	Entity second = world.Scene.CreateEntityWithUUID(UUID(20), "Second");
	second.AddComponent<EnvironmentComponent>().Environment = AssetHandle(0xb);
	Entity first = world.Scene.CreateEntityWithUUID(UUID(10), "First");
	EnvironmentComponent& settings = first.AddComponent<EnvironmentComponent>();
	settings.Intensity = 3.0f;
	settings.Rotation = 90.0f;
	settings.SkyboxVisible = false;
	settings.SkyboxBlur = 0.25f;
	RenderEnvironment environment = extracted();
	CHECK(environment.Map == AssetHandle(0xd0)); // names none: the project's default
	CHECK(environment.Intensity == 3.0f);
	CHECK(environment.Rotation == 90.0f);
	CHECK_FALSE(environment.SkyboxVisible);
	CHECK(environment.SkyboxBlur == 0.25f);

	// Without a project default it gets the built-in sky.
	world.Extraction->SetRenderingSettings({});
	CHECK(extracted().Map == EnvironmentMap::SkyHandle);

	// An inactive entity's component does not apply.
	world.Scene.SetEnabled(first, false);
	environment = extracted();
	CHECK(environment.Map == AssetHandle(0xb));
	CHECK(environment.Intensity == DefaultEnvironmentIntensity);
}

TEST_CASE("Renderer: engine debug shapes outline lights and camera frusta")
{
	RenderScene scene;
	RenderPointLight bulb;
	bulb.Light.Range = 4.0f;
	scene.PointLights.push_back(bulb);
	scene.DirectionalLights.emplace_back();
	scene.SpotLights.emplace_back();
	RenderCamera camera;
	camera.Camera.Far = 1000.0f;
	scene.Cameras.push_back(camera);

	DebugDrawList none;
	SceneRenderer::AppendDebugShapes(scene, DebugShapes::None, 1.0f, 1.0f, none);
	CHECK(none.IsEmpty());

	DebugDrawList lights;
	SceneRenderer::AppendDebugShapes(scene, DebugShapes::Lights, 1.0f, 1.0f, lights);
	// Directional: a circle and its direction; point: a marker and the range; spot: the cone's rim and four edges.
	CHECK(lights.GetLineCount() == (32 + 1) + 2 * (3 * 32) + (32 + 4));

	DebugDrawList cameras;
	SceneRenderer::AppendDebugShapes(scene, DebugShapes::Cameras, 1.0f, 1.0f, cameras);
	REQUIRE(cameras.GetLineCount() == 12);
	float farthest = 0.0f;
	for (const DebugLine& line : cameras.GetLines())
	{
		farthest = std::max({ farthest, -line.Start.z, -line.End.z });
	}
	CHECK(farthest == doctest::Approx(100.1f)); // the drawn far plane is capped
}

TEST_CASE("Renderer: render components are reflected and round-trip through scene files")
{
	EngineTypes types;
	constexpr std::array<const char*, 7> Names = { "MeshRenderer", "Camera",      "DirectionalLight", "PointLight",
		                                           "SpotLight",    "Environment", "PostProcess" };
	for (const char* name : Names)
	{
		CAPTURE(name);
		CHECK(types.Registry.FindComponent(name) != nullptr);
	}
	const ComponentInfo* meshRenderer = types.Registry.FindComponent("MeshRenderer");
	REQUIRE(meshRenderer != nullptr);
	const FieldInfo* overrides = meshRenderer->FindField("MaterialOverrides");
	REQUIRE(overrides != nullptr);
	CHECK(overrides->Type == FieldType::Array);
	CHECK(overrides->ElementType == FieldType::AssetHandle);
	CHECK(overrides->Attributes.AssetTypes == std::vector<std::string>{ "Material" });

	// Every field through SetValue / GetValue on components added by reflection.
	World reflected(types.Registry);
	Entity target = reflected.CreateEntity("Reflected");
	for (const char* name : Names)
	{
		const ComponentInfo* info = types.Registry.FindComponent(name);
		REQUIRE(info != nullptr);
		void* component = info->Add(target);
		REQUIRE(component != nullptr);
		for (const FieldInfo& field : info->GetFields())
		{
			CAPTURE(name);
			CAPTURE(field.Name);
			const FieldValue changed = MakeDifferentValue(field, field.GetValue(component));
			REQUIRE(field.SetValue(component, changed));
			CHECK(field.GetValue(component) == changed);
		}
	}

	// A value other than the default in every field, so a field registered against the wrong member shows.
	World world(types.Registry);
	world.SetSeed(5);
	Entity entity = world.CreateEntityWithUUID(UUID(7), "Lamp"); // the random generator stays at the seed
	MeshRendererComponent renderer;
	renderer.Mesh = MeshFactory::GetHandle(PrimitiveMesh::Torus);
	renderer.SubmeshIndex = 0;
	renderer.MaterialOverrides = { UUID(5), UUID() };
	renderer.CastShadows = false;
	renderer.ReceiveShadows = false;
	renderer.Visible = false;
	entity.AddComponent<MeshRendererComponent>(renderer);
	CameraComponent camera;
	camera.Projection = ProjectionType::Orthographic;
	camera.VerticalFOV = 35.0f;
	camera.Near = 0.25f;
	camera.Far = 250.0f;
	camera.OrthoSize = 7.5f;
	camera.Primary = false;
	camera.ClearColor = glm::vec4(0.1f, 0.2f, 0.3f, 0.5f);
	entity.AddComponent<CameraComponent>(camera);
	const DirectionalLightComponent sun{ glm::vec3(1.0f, 0.9f, 0.8f), 5000.0f, false };
	entity.AddComponent<DirectionalLightComponent>(sun);
	const PointLightComponent bulb{ glm::vec3(0.5f, 0.6f, 0.7f), 1200.0f, 7.5f };
	entity.AddComponent<PointLightComponent>(bulb);
	const SpotLightComponent spot{ glm::vec3(0.2f, 0.4f, 0.6f), 900.0f, 12.0f, 10.0f, 45.0f };
	entity.AddComponent<SpotLightComponent>(spot);

	const Result<std::string> text = SceneSerializer::Serialize(world, {});
	REQUIRE(text.HasValue());
	CHECK(text->find("\"Projection\": \"Orthographic\"") != std::string::npos);
	World loaded(types.Registry);
	LoadReport report;
	REQUIRE(SceneSerializer::Deserialize(loaded, *text, "Test.gscene", report).HasValue());
	CHECK(report.IsEmpty());
	Entity copy = loaded.FindEntityByName("Lamp");
	REQUIRE(copy);
	const MeshRendererComponent& loadedRenderer = copy.GetComponent<MeshRendererComponent>();
	CHECK(loadedRenderer.Mesh == renderer.Mesh);
	CHECK(loadedRenderer.SubmeshIndex == renderer.SubmeshIndex);
	CHECK(loadedRenderer.MaterialOverrides == renderer.MaterialOverrides);
	CHECK(loadedRenderer.CastShadows == renderer.CastShadows);
	CHECK(loadedRenderer.ReceiveShadows == renderer.ReceiveShadows);
	CHECK(loadedRenderer.Visible == renderer.Visible);
	const CameraComponent& loadedCamera = copy.GetComponent<CameraComponent>();
	CHECK(loadedCamera.Projection == camera.Projection);
	CHECK(loadedCamera.VerticalFOV == camera.VerticalFOV);
	CHECK(loadedCamera.Near == camera.Near);
	CHECK(loadedCamera.Far == camera.Far);
	CHECK(loadedCamera.OrthoSize == camera.OrthoSize);
	CHECK(loadedCamera.Primary == camera.Primary);
	CHECK(loadedCamera.ClearColor == camera.ClearColor);
	const DirectionalLightComponent& loadedSun = copy.GetComponent<DirectionalLightComponent>();
	CHECK(loadedSun.Color == sun.Color);
	CHECK(loadedSun.Illuminance == sun.Illuminance);
	CHECK(loadedSun.CastShadows == sun.CastShadows);
	const PointLightComponent& loadedBulb = copy.GetComponent<PointLightComponent>();
	CHECK(loadedBulb.Color == bulb.Color);
	CHECK(loadedBulb.Intensity == bulb.Intensity);
	CHECK(loadedBulb.Range == bulb.Range);
	const SpotLightComponent& loadedSpot = copy.GetComponent<SpotLightComponent>();
	CHECK(loadedSpot.Color == spot.Color);
	CHECK(loadedSpot.Intensity == spot.Intensity);
	CHECK(loadedSpot.Range == spot.Range);
	CHECK(loadedSpot.InnerConeAngle == spot.InnerConeAngle);
	CHECK(loadedSpot.OuterConeAngle == spot.OuterConeAngle);
	CHECK(loaded.ComputeStateHash() == world.ComputeStateHash());
	// Saving the loaded world gives the same bytes.
	const Result<std::string> resaved = SceneSerializer::Serialize(loaded, {});
	REQUIRE(resaved.HasValue());
	CHECK(*resaved == *text);
}

TEST_CASE("Renderer: a snapped entity takes its subtree along and a reset starts a new history epoch")
{
	ExtractionWorld world;
	Entity parent = world.Add("Parent", glm::vec3(0.0f));
	Entity child = world.Add("Child", glm::vec3(0.0f, 1.0f, 0.0f));
	child.AddComponent<MeshRendererComponent>().Mesh = MeshFactory::GetHandle(PrimitiveMesh::Cube);
	REQUIRE(world.Scene.SetParent(child, parent).HasValue());
	world.Scene.Tick(Tick60);
	const RenderScene& scene = world.Extraction->GetRenderScene();
	const uint64_t epoch = scene.HistoryEpoch;
	CHECK(epoch != 0);

	parent.GetComponent<TransformComponent>().Translation = glm::vec3(50.0f, 0.0f, 0.0f);
	world.Extraction->Snap(parent.GetUUID());
	world.Extraction->Snap(UUID(12345)); // an entity that is gone is no error
	world.Scene.Tick(Tick60);
	REQUIRE(scene.DrawItems.size() == 1);
	CHECK(glm::vec3(scene.DrawItems[0].Transform.Previous[3]) == glm::vec3(50.0f, 1.0f, 0.0f));
	CHECK(scene.HistoryEpoch == epoch); // the teleport of a thing keeps what renderers accumulated

	world.Extraction->ResetHistory();
	world.Scene.Tick(Tick60);
	CHECK(scene.HistoryEpoch != epoch);
	ExtractionWorld other;
	other.Scene.Tick(Tick60);
	CHECK(other.Extraction->GetRenderScene().HistoryEpoch != scene.HistoryEpoch);
}

TEST_CASE("Renderer: a teleported camera starts a new history")
{
	ExtractionWorld world;
	Entity player = world.Add("Player", glm::vec3(0.0f));
	Entity eye = world.Add("Eye", glm::vec3(0.0f, 1.8f, 0.0f));
	eye.AddComponent<CameraComponent>();
	REQUIRE(world.Scene.SetParent(eye, player).HasValue());
	world.Scene.CreateEntityWithUUID(UUID(1), "Other").AddComponent<TransformComponent>();
	Entity other = world.Scene.TryGetEntity(UUID(1));
	other.AddComponent<CameraComponent>();
	const RenderScene& scene = world.Extraction->GetRenderScene();
	const auto epochOf = [&](Entity camera) {
		const auto found = std::ranges::find(scene.Cameras, camera.GetUUID(), &RenderCamera::Entity);
		REQUIRE(found != scene.Cameras.end());
		return RenderView::FromCamera(*found, 1.0f, 1.0f).HistoryEpoch;
	};
	world.Scene.Tick(Tick60);
	const uint64_t before = epochOf(eye);
	const uint64_t otherBefore = epochOf(other);

	// Moving the player is no cut; snapping it (the camera follows) is one for every later frame.
	player.GetComponent<TransformComponent>().Translation.x = 5.0f;
	world.Scene.Tick(Tick60);
	CHECK(epochOf(eye) == before);
	world.Extraction->Snap(player.GetUUID());
	world.Scene.Tick(Tick60);
	const uint64_t after = epochOf(eye);
	CHECK(after != before);
	world.Scene.Tick(Tick60);
	CHECK(epochOf(eye) == after);
	CHECK(epochOf(other) == otherBefore);
	world.Extraction->Snap(player.GetUUID());
	world.Scene.Tick(Tick60);
	CHECK(epochOf(eye) != after);
}

TEST_CASE("Renderer: nothing of the presentation reaches the world's state hash")
{
	// Two worlds that simulate the same and are shown differently.
	const auto run = [](bool cut, float exposure) {
		ExtractionWorld world;
		Entity camera = world.Scene.CreateEntityWithUUID(UUID(7), "Camera");
		camera.AddComponent<TransformComponent>();
		camera.AddComponent<CameraComponent>();
		camera.AddComponent<PostProcessComponent>().Exposure = ExposureMode::Auto;
		world.Scene.CreateEntityWithUUID(UUID(8), "Sky").AddComponent<EnvironmentComponent>();
		RenderingSettings settings;
		settings.ExposureEV100 = exposure;
		settings.Environment = UUID(0x99);
		world.Extraction->SetRenderingSettings(settings);
		for (int tick = 0; tick < 5; ++tick)
		{
			camera.GetComponent<TransformComponent>().Translation.x = static_cast<float>(tick);
			if (cut)
			{
				world.Extraction->Snap(camera.GetUUID());
				world.Extraction->GetDebugDraw().DrawLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
			}
			if (cut && tick == 3)
			{
				world.Extraction->ResetHistory();
			}
			world.Scene.Tick(Tick60);
		}
		return world.Scene.ComputeStateHash();
	};
	CHECK(run(false, 15.0f) == run(true, 3.0f));
}

TEST_CASE("Renderer: extraction gives cameras the project's exposure")
{
	ExtractionWorld world;
	world.Add("Camera", glm::vec3(0.0f)).AddComponent<CameraComponent>();
	world.Scene.Tick(Tick60);
	const RenderScene& scene = world.Extraction->GetRenderScene();
	REQUIRE(scene.Cameras.size() == 1);
	CHECK(RenderView::FromCamera(scene.Cameras[0], 1.0f, 1.0f).ExposureEV100 == 15.0f);

	RenderingSettings settings;
	settings.ExposureEV100 = 9.5f;
	world.Extraction->SetRenderingSettings(settings);
	world.Scene.Tick(Tick60);
	CHECK(scene.Rendering.ExposureEV100 == 9.5f);
	CHECK(RenderView::FromCamera(scene.Cameras[0], 1.0f, 1.0f).ExposureEV100 == 9.5f);
}

TEST_CASE("Renderer: extraction gives each camera its post-processing or the global one")
{
	ExtractionWorld world;
	const auto addCamera = [&](uint64_t id) {
		Entity camera = world.Scene.CreateEntityWithUUID(UUID(id), "Camera");
		camera.AddComponent<TransformComponent>();
		camera.AddComponent<CameraComponent>();
		return camera;
	};
	const Entity plain = addCamera(1);
	Entity own = addCamera(2);
	own.AddComponent<PostProcessComponent>().Contrast = 1.5f;
	world.Scene.Tick(Tick60);
	// A camera's component is not global: the other camera and views of their own get none.
	CHECK_FALSE(world.Extraction->GetRenderScene().Post.has_value());
	CHECK_FALSE(world.Extraction->GetRenderScene().Cameras[0].Post.has_value());

	// Of the entities without a camera the one with the smallest UUID is the global volume.
	world.Scene.CreateEntityWithUUID(UUID(9), "Later").AddComponent<PostProcessComponent>().Saturation = 0.5f;
	world.Scene.CreateEntityWithUUID(UUID(8), "Global").AddComponent<PostProcessComponent>().Saturation = 0.25f;
	world.Scene.Tick(Tick60);
	const RenderScene& scene = world.Extraction->GetRenderScene();
	REQUIRE(scene.Post.has_value());
	CHECK(scene.Post->Saturation == 0.25f);
	REQUIRE(scene.Cameras.size() == 2);
	CHECK(scene.Cameras[0].Post->Saturation == 0.25f);
	CHECK(scene.Cameras[1].Post->Saturation == 1.0f);
	CHECK(scene.Cameras[1].Post->Contrast == 1.5f);
	CHECK(RenderView::FromCamera(scene.Cameras[1], 1.0f, 1.0f).Post->Contrast == 1.5f);
	CHECK(plain.IsValid());
}
