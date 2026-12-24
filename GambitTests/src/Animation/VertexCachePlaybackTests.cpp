#include "Animation/GltfBuilder.h"
#include "Renderer/VertexCacheTestSupport.h"

#include "Gambit/Animation/AnimationSystem.h"
#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Renderer/MeshSource.h"
#include "Gambit/Renderer/Model.h"
#include "Gambit/Renderer/ModelUtils.h"

#include <doctest/doctest.h>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// An entity that draws a quad of four vertices and plays a cache of four frames at 2 per second on it.
	struct CacheScene
	{
		RendererProject Project;
		Scope<World> Scene;
		Entity Flag;
		AssetHandle Cache;

		explicit CacheScene(uint32_t cacheVertices = 4, bool morph = false)
		{
			GltfBuilder gltf;
			const int positions =
				gltf.Accessor<float>({ 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0 }, GltfBuilder::Float, "VEC3");
			gltf.Document["accessors"][positions]["min"] = { 0, 0, 0 };
			gltf.Document["accessors"][positions]["max"] = { 1, 1, 0 };
			const int indices = gltf.Accessor<uint16_t>({ 0, 1, 2, 2, 1, 3 }, GltfBuilder::UnsignedShort, "SCALAR");
			Json primitive{ { "attributes", { { "POSITION", positions } } }, { "indices", indices } };
			if (morph)
			{
				primitive["targets"] = Json::array({ Json{ { "POSITION", positions } } });
			}
			gltf.Document["meshes"] = Json::array({ Json{ { "primitives", Json::array({ primitive }) } } });
			gltf.Document["nodes"] = Json::array({ Json{ { "name", "Flag" }, { "mesh", 0 } } });
			gltf.Document["scenes"] = Json::array({ Json{ { "nodes", { 0 } } } });
			Project.Directory.WriteFile("Assets/Flag.gltf", gltf.Text());
			const std::vector<std::byte> file = MakeTestCache(cacheVertices, 4, 2.0f);
			Project.Directory.WriteFile(
				"Assets/Flag.gvcache", std::string_view(reinterpret_cast<const char*>(file.data()), file.size()));
			Project.Assets.Scan();
			Cache = Project.Assets.GetHandle("Assets/Flag.gvcache");
			const Ref<Model> model = Project.Assets.GetAsset<Model>(Project.Assets.GetHandle("Assets/Flag.gltf"));
			REQUIRE(model != nullptr);
			Scene = CreateScope<World>(Project.Types.Registry);
			REQUIRE(ModelUtils::Instantiate(*Scene, *model).HasValue());
			REQUIRE(AttachAnimation(*Scene, { &Project.Assets }).HasValue());
			Flag = Scene->FindEntityByName("Flag");
			Flag.AddComponent<VertexCacheComponent>().Cache = Cache;
		}

		[[nodiscard]] VertexCacheComponent& Playback() { return Flag.GetComponent<VertexCacheComponent>(); }
		void Step(float seconds = 0.25f) { Scene->Tick(TimeStep(seconds), SimulationMode::Play); }
		[[nodiscard]] std::span<const std::string> Problems() const
		{
			return AnimationWorld::Find(*Scene)->GetProblems();
		}
	};
}

TEST_CASE("Animation: a vertex cache advances with the tick, wraps in a loop and holds at the end otherwise")
{
	CacheScene scene;
	scene.Step();
	CHECK(scene.Playback().Time == 0.25);
	for (int tick = 0; tick < 7; ++tick)
	{
		scene.Step();
	}
	CHECK(scene.Playback().Time == 0.0); // 4 frames at 2 per second are 2 seconds
	scene.Playback().Speed = -1.0f;
	scene.Step();
	CHECK(scene.Playback().Time == 1.75);
	scene.Playback().Loop = false;
	scene.Playback().Speed = 3.0f;
	scene.Step();
	CHECK(scene.Playback().Time == 1.5); // the last frame
	scene.Playback().Speed = -100.0f;
	scene.Step();
	CHECK(scene.Playback().Time == 0.0);
	scene.Playback().Speed = 1.0f;
	scene.Playback().Playing = false;
	scene.Step();
	CHECK(scene.Playback().Time == 0.0);
	scene.Playback().Playing = true;
	scene.Scene->Tick(TimeStep(0.25f), SimulationMode::Edit);
	CHECK(scene.Playback().Time == 0.0); // editing moves no time
	CHECK(scene.Problems().empty());
}

TEST_CASE("Animation: a copy of a world plays its vertex caches alike, and their time is in the state hash")
{
	CacheScene scene;
	const uint64_t before = scene.Scene->ComputeStateHash();
	scene.Step();
	CHECK(scene.Scene->ComputeStateHash() != before);
	const Scope<World> copy = World::Copy(*scene.Scene);
	REQUIRE(AttachAnimation(*copy, { &scene.Project.Assets }).HasValue());
	for (int tick = 0; tick < 10; ++tick)
	{
		scene.Step(1.0f / 60.0f);
		copy->Tick(TimeStep(1.0f / 60.0f), SimulationMode::Play);
		REQUIRE(copy->ComputeStateHash() == scene.Scene->ComputeStateHash());
	}
}

TEST_CASE("Animation: a vertex cache that cannot be played is a problem of the simulation (D-113)")
{
	const auto problem = [](CacheScene& scene, std::string_view what) {
		scene.Step();
		scene.Step();
		REQUIRE(scene.Problems().size() == 1);
		CHECK_MESSAGE(scene.Problems()[0].find(what) != std::string::npos, scene.Problems()[0]);
	};
	{
		CacheScene scene(5);
		problem(scene, "has 5 vertices and the mesh 4");
	}
	{
		CacheScene scene(4, true);
		problem(scene, "not both");
	}
	{
		CacheScene scene;
		scene.Playback().Cache = UUID(1234);
		problem(scene, "cannot be loaded");
	}
	{
		CacheScene scene;
		scene.Playback().Cache = scene.Project.Assets.GetHandle("Assets/Flag.gltf");
		problem(scene, "cannot be loaded");
	}
	{
		CacheScene scene;
		scene.Flag.GetComponent<MeshRendererComponent>().Mesh = scene.Project.Assets.GetHandle("Assets/Flag.gltf");
		problem(scene, "drawn whole");
	}
	{
		CacheScene scene;
		scene.Playback().Cache = {};
		scene.Step();
		CHECK(scene.Problems().empty());
		CHECK(scene.Playback().Time == 0.0);
	}
}

TEST_CASE("Animation: the vertices of a vertex cache are those of the file, whatever the importer splits (D-151)")
{
	// Two primitives without normals: flat shading gives every corner of a triangle a vertex of its own.
	GltfBuilder gltf;
	const int positions = gltf.Accessor<float>({ 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0 }, GltfBuilder::Float, "VEC3");
	gltf.Document["accessors"][positions]["min"] = { 0, 0, 0 };
	gltf.Document["accessors"][positions]["max"] = { 1, 1, 0 };
	const int indices = gltf.Accessor<uint16_t>({ 0, 1, 2, 2, 1, 3 }, GltfBuilder::UnsignedShort, "SCALAR");
	const Json primitive{ { "attributes", { { "POSITION", positions } } }, { "indices", indices } };
	gltf.Document["meshes"] = Json::array({ Json{ { "primitives", Json::array({ primitive, primitive }) } } });
	gltf.Document["nodes"] = Json::array({ Json{ { "name", "Flag" }, { "mesh", 0 } } });
	gltf.Document["scenes"] = Json::array({ Json{ { "nodes", { 0 } } } });
	RendererProject project;
	project.Directory.WriteFile("Assets/Flag.gltf", gltf.Text());
	project.Assets.Scan();
	const Ref<Model> model = project.Assets.GetAsset<Model>(project.Assets.GetHandle("Assets/Flag.gltf"));
	REQUIRE(model != nullptr);
	const Ref<MeshSource> mesh = project.Assets.GetAsset<MeshSource>(model->GetNodes()[0].Mesh);
	REQUIRE(mesh != nullptr);
	const MeshData& data = mesh->GetData();
	REQUIRE(data.GetVertexCount() == 12);
	CHECK(data.GetSourceVertexCount() == 8);
	const std::array<uint32_t, 4> corner{ 0, 1, 2, 3 };
	const std::array<glm::vec3, 4> places{ glm::vec3(0, 0, 0), glm::vec3(1, 0, 0), glm::vec3(0, 1, 0),
		                                   glm::vec3(1, 1, 0) };
	for (size_t vertex = 0; vertex < data.GetVertexCount(); ++vertex)
	{
		const uint32_t source = data.GetSourceVertex(vertex);
		CAPTURE(vertex);
		CHECK(data.Positions[vertex] == places[corner[source % 4]]);
		CHECK((source >= 4) == (vertex >= 6));
	}
}
