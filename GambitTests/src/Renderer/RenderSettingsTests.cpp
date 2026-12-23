#include <doctest/doctest.h>

#include "Renderer/RenderFixture.h"
#include "TestUtils/GpuTest.h"

#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/Systems/TransformSystem.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Renderer/MeshFactory.h"
#include "Gambit/Renderer/Systems/RenderExtractionSystem.h"

#include <cmath>

using namespace Gambit;
using namespace Gambit::Tests;

TEST_CASE("Renderer: render settings come from the scene's component, else from the project")
{
	EngineTypes types;
	World world(types.Registry);
	REQUIRE(world.GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
	auto owned = CreateScope<RenderExtractionSystem>();
	RenderExtractionSystem& extraction = *owned;
	REQUIRE(world.GetScheduler().AddSystem(std::move(owned)).HasValue());
	RenderingSettings project;
	project.Shadows.CascadeCount = 2;
	project.AmbientOcclusion.Radius = 2.0f;
	CHECK(project.AntiAliasing == AntiAliasingMode::SMAA);
	project.AntiAliasing = AntiAliasingMode::None;
	extraction.SetRenderingSettings(project);

	world.Tick(TimeStep(1.0f / 60.0f));
	CHECK(extraction.GetRenderScene().Shadows.CascadeCount == 2);
	CHECK(extraction.GetRenderScene().AmbientOcclusion.Radius == 2.0f);
	CHECK(extraction.GetRenderScene().DebugView == RenderDebugView::None);
	CHECK(extraction.GetRenderScene().AntiAliasing == AntiAliasingMode::None);

	// The component replaces the project's settings as a whole; the smallest UUID wins.
	RenderSettingsComponent first;
	first.Shadows.CascadeCount = 3;
	first.DebugView = RenderDebugView::Normals;
	RenderSettingsComponent second;
	second.Shadows.CascadeCount = 1;
	world.CreateEntityWithUUID(UUID(7), "second").AddComponent<RenderSettingsComponent>(second);
	Entity chosen = world.CreateEntityWithUUID(UUID(3), "first");
	chosen.AddComponent<RenderSettingsComponent>(first);
	world.Tick(TimeStep(1.0f / 60.0f));
	CHECK(extraction.GetRenderScene().Shadows.CascadeCount == 3);
	CHECK(extraction.GetRenderScene().AmbientOcclusion.Radius == AmbientOcclusionSettings{}.Radius);
	CHECK(extraction.GetRenderScene().DebugView == RenderDebugView::Normals);
	// A component that says nothing about anti-aliasing has its own default, not the project's (D-134).
	CHECK(extraction.GetRenderScene().AntiAliasing == AntiAliasingMode::SMAA);

	// Inactive entities do not count.
	world.SetEnabled(chosen, false);
	world.Tick(TimeStep(1.0f / 60.0f));
	CHECK(extraction.GetRenderScene().Shadows.CascadeCount == 1);
}

TEST_CASE("Renderer: the normal view shows the prepass's view-space normals" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	for (const nvrhi::Format format :
	     { nvrhi::Format::SRGBA8_UNORM, nvrhi::Format::RGBA8_UNORM, nvrhi::Format::RGBA16_FLOAT })
	{
		CAPTURE(static_cast<int>(format));
		RenderFixture fixture(device, 64, 64, format);
		RenderScene scene;
		// A quad turned 30 degrees about +Y in front of the camera, which looks down -Z.
		const glm::quat turn = glm::angleAxis(glm::radians(30.0f), glm::vec3(0.0f, 1.0f, 0.0f));
		scene.DrawItems.push_back(
			MakeDraw(MeshFactory::GetHandle(PrimitiveMesh::Quad), Place(glm::vec3(0.0f), 1.5f, turn)));
		RenderView view = MakeView(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f), CameraComponent{}, 1.0f);
		view.DebugView = RenderDebugView::Normals;
		fixture.Render(scene, view);
		const Image image = ReadBack(device, fixture.Target);
		// n * 0.5 + 0.5 of (sin 30, 0, cos 30) as a display value; float targets hold it decoded to linear.
		glm::vec3 shown = glm::vec3(image.GetPixel(32, 32));
		if (format == nvrhi::Format::RGBA16_FLOAT)
		{
			shown = glm::vec3(LinearToSrgb(shown.r), LinearToSrgb(shown.g), LinearToSrgb(shown.b));
		}
		CHECK(shown.r == doctest::Approx(0.75f).epsilon(0.01));
		CHECK(shown.g == doctest::Approx(0.5f).epsilon(0.01));
		CHECK(shown.b == doctest::Approx(0.933f).epsilon(0.01));
		CHECK(glm::vec3(image.GetPixel(1, 1)) == glm::vec3(0.0f));
	}
}

TEST_CASE(
	"Renderer: views without surfaces can be resized while their frames are in flight" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderScene scene;
	const RenderView view = MakeView(glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f), CameraComponent{}, 1.0f);
	RenderFixture small(device, 32, 32);
	const nvrhi::TextureHandle large = CreateTarget(device, 64, 48, nvrhi::Format::SRGBA8_UNORM);
	const nvrhi::FramebufferHandle largeFramebuffer =
		device.GetNvrhiDevice()->createFramebuffer(nvrhi::FramebufferDesc().addColorAttachment(large));
	for (int frame = 0; frame < 4; ++frame)
	{
		small.Render(scene, view);
		REQUIRE(small.Renderer.Render(scene, view, 1.0f, largeFramebuffer).HasValue());
	}
}
