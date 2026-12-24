#include "Animation/GltfBuilder.h"
#include "Renderer/RendererTestSupport.h"

#include "Gambit/Physics/PhysicsSystem.h"
#include "Gambit/Physics/PhysicsWorld.h"
#include "Gambit/Renderer/MeshSource.h"
#include "Gambit/Renderer/ModelUtils.h"

#include "Gambit/ECS/Systems/TransformSystem.h"

#include <doctest/doctest.h>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// A document of box meshes under named nodes.
	struct Proxies
	{
		GltfBuilder Gltf;

		Proxies()
		{
			Gltf.Document["meshes"] = Json::array();
			Gltf.Document["nodes"] = Json::array();
		}

		int Box(const glm::vec3& min, const glm::vec3& max)
		{
			std::vector<float> positions;
			for (int corner = 0; corner < 8; ++corner)
			{
				positions.push_back((corner & 1) != 0 ? max.x : min.x);
				positions.push_back((corner & 2) != 0 ? max.y : min.y);
				positions.push_back((corner & 4) != 0 ? max.z : min.z);
			}
			const std::vector<uint16_t> indices = { 0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4,
				                                    2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5 };
			const int position = Gltf.Accessor(positions, GltfBuilder::Float, "VEC3");
			Gltf.Document["accessors"][position]["min"] = { min.x, min.y, min.z };
			Gltf.Document["accessors"][position]["max"] = { max.x, max.y, max.z };
			const int index = Gltf.Accessor(indices, GltfBuilder::UnsignedShort, "SCALAR");
			Gltf.Document["meshes"].push_back(Json{
				{ "primitives",
			      Json::array({ Json{ { "attributes", { { "POSITION", position } } }, { "indices", index } } }) } });
			return static_cast<int>(Gltf.Document["meshes"].size() - 1);
		}

		Json& Node(const std::string& name, int mesh = -1)
		{
			Json node{ { "name", name } };
			if (mesh >= 0)
			{
				node["mesh"] = mesh;
			}
			Gltf.Document["nodes"].push_back(std::move(node));
			return Gltf.Document["nodes"].back();
		}

		[[nodiscard]] Ref<Model> Load(RendererProject& project, const Json& settings = Json::object())
		{
			Json scene = Json::array();
			for (size_t index = 0; index < Gltf.Document["nodes"].size(); ++index)
			{
				scene.push_back(index);
			}
			Gltf.Document["scenes"] = Json::array({ Json{ { "nodes", scene } } });
			project.Directory.WriteFile("Assets/P.gltf", Gltf.Text());
			project.Assets.Scan();
			const AssetHandle handle = project.Assets.GetHandle("Assets/P.gltf");
			REQUIRE(project.Assets.SetImportSettings(handle, settings).HasValue());
			return project.Assets.GetAsset<Model>(handle);
		}
	};

	const ModelNode& Find(const Model& model, std::string_view name)
	{
		const auto found = std::ranges::find(model.GetNodes(), name, &ModelNode::Name);
		REQUIRE(found != model.GetNodes().end());
		return *found;
	}

	size_t Count(const ScopedLogCapture& log, std::string_view text)
	{
		return static_cast<size_t>(std::ranges::count_if(
			log.GetEntries(), [text](const LogEntry& entry) { return entry.Message.find(text) != std::string::npos; }));
	}

	bool Near(const glm::vec3& a, const glm::vec3& b)
	{
		return glm::length(a - b) < 1e-5f;
	}
}

TEST_CASE("Renderer: nodes named as colliders become colliders and are not drawn (D-142)")
{
	Proxies file;
	const int floor = file.Box({ -5, -0.5f, -5 }, { 5, 0, 5 });
	const int crate = file.Box({ -1, 0, -2 }, { 1, 1, 2 });
	const int tall = file.Box({ -0.3f, 0, -0.4f }, { 0.3f, 4, 0.4f });
	const int flat = file.Box({ 0, 0, 0 }, { 1, 0, 1 });
	file.Node("Floor_COL", floor);
	file.Node("Rock_CONVEXCOL", crate);
	file.Node("Crate_BOXCOL", crate);
	file.Node("Ball_SPHERECOL.001", crate); // as a tool makes a second one unique
	file.Node("Post_CAPSULECOL", tall);
	file.Node("Stump_CAPSULECOL", file.Box({ 0, 0, 0 }, { 1, 1, 1 })); // too short for a straight part
	file.Node("Sheet_BOXCOL", flat);
	file.Node("Plain_col", crate);
	file.Node("Empty_BOXCOL");
	RendererProject project;
	const ScopedLogCapture log;
	const Ref<Model> model = file.Load(project);
	REQUIRE(model != nullptr);
	CHECK(Count(log, "'Empty_BOXCOL' is named as a collider but has no mesh") == 1);

	for (const ModelNode& node : model->GetNodes())
	{
		CHECK(node.Mesh.IsValid() == (node.Name == "Plain_col")); // the names are exact
	}
	const AssetHandle floorMesh = model->GetSubAssetHandles(AssetType::Mesh).at(0);
	CHECK(Find(*model, "Floor_COL").MeshCollider->Mesh == floorMesh);
	CHECK(Find(*model, "Rock_CONVEXCOL").HullCollider->Mesh.IsValid());
	const BoxColliderComponent& box = *Find(*model, "Crate_BOXCOL").BoxCollider;
	CHECK(Near(box.HalfExtents, { 1, 0.5f, 2 }));
	CHECK(Near(box.Offset, { 0, 0.5f, 0 }));
	const SphereColliderComponent& sphere = *Find(*model, "Ball_SPHERECOL.001").SphereCollider;
	CHECK(sphere.Radius == doctest::Approx(std::sqrt(1.0f + 0.25f + 4.0f)));
	CHECK(Near(sphere.Offset, { 0, 0.5f, 0 }));
	const CapsuleColliderComponent& capsule = *Find(*model, "Post_CAPSULECOL").CapsuleCollider;
	CHECK(capsule.Radius == doctest::Approx(0.5f));
	CHECK(capsule.HalfHeight == doctest::Approx(1.5f));
	CHECK(Near(capsule.Offset, { 0, 2, 0 }));
	CHECK(Near(capsule.Rotation * glm::vec3(0, 1, 0), { 0, 1, 0 }));
	CHECK(Find(*model, "Stump_CAPSULECOL").SphereCollider.has_value());
	CHECK(Find(*model, "Sheet_BOXCOL").BoxCollider->HalfExtents.y == doctest::Approx(0.001f));

	// Physics takes them as they are: the box, the floor's triangles.
	World world(project.Types.Registry);
	REQUIRE(ModelUtils::Instantiate(world, *model).HasValue());
	CHECK(world.FindEntityByName("Crate_BOXCOL").HasComponent<BoxColliderComponent>());
	CHECK_FALSE(world.FindEntityByName("Crate_BOXCOL").HasComponent<MeshRendererComponent>());
	REQUIRE(world.GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
	REQUIRE(AttachPhysics(world, { {}, &project.Assets }).HasValue());
	world.Tick(TimeStep(1.0f / 60.0f));
	CHECK(PhysicsWorld::Find(world)->GetProblems().empty());
	const std::optional<RayHit> hit = PhysicsWorld::Find(world)->Raycast({ 4.0f, 3.0f, 0.0f }, { 0, -1, 0 }, 10.0f);
	REQUIRE(hit.has_value());
	CHECK(hit->Entity == world.FindEntityByName("Floor_COL").GetUUID());
}

TEST_CASE("Renderer: a capsule proxy lies along its longest side")
{
	for (int axis = 0; axis < 3; ++axis)
	{
		CAPTURE(axis);
		glm::vec3 half(0.2f);
		half[axis] = 2.0f;
		Proxies file;
		file.Node("Rail_CAPSULECOL", file.Box(-half, half));
		RendererProject project;
		const Ref<Model> model = file.Load(project);
		REQUIRE(model != nullptr);
		const CapsuleColliderComponent& capsule = *model->GetNodes()[0].CapsuleCollider;
		glm::vec3 expected(0.0f);
		expected[axis] = 1.0f;
		CHECK(std::abs(glm::dot(capsule.Rotation * glm::vec3(0, 1, 0), expected)) == doctest::Approx(1.0f));
		CHECK(capsule.Radius + capsule.HalfHeight == doctest::Approx(2.0f));
	}
}

TEST_CASE("Renderer: the import settings decide about colliders, lights and cameras (D-142)")
{
	Proxies file;
	const int crate = file.Box({ -1, -1, -1 }, { 1, 1, 1 });
	file.Node("Crate_BOXCOL", crate);
	file.Node("Lamp")["extensions"] = { { "KHR_lights_punctual", { { "light", 0 } } } };
	file.Node("Broken")["extensions"] = { { "KHR_lights_punctual", { { "light", 1 } } } };
	file.Node("View")["camera"] = 0;
	file.Node("NoView")["camera"] = 1;
	file.Gltf.Document["extensionsUsed"] = { "KHR_lights_punctual" };
	file.Gltf.Document["extensions"] = {
		{ "KHR_lights_punctual",
		  { { "lights",
		      Json::array({ Json{ { "type", "point" }, { "intensity", 2.0 } },
		                    Json{ { "type", "point" }, { "intensity", -1.0 } } }) } } }
	};
	file.Gltf.Document["cameras"] =
		Json::array({ Json{ { "type", "perspective" }, { "perspective", { { "yfov", 1.0 }, { "znear", 0.1 } } } },
	                  Json{ { "type", "perspective" }, { "perspective", { { "yfov", 4.0 }, { "znear", 0.1 } } } } });
	{
		RendererProject project;
		const Ref<Model> model = file.Load(project);
		REQUIRE(model != nullptr);
		CHECK(Find(*model, "Crate_BOXCOL").BoxCollider.has_value());
		CHECK_FALSE(Find(*model, "Lamp").PointLight.has_value());
		CHECK_FALSE(Find(*model, "View").Camera.has_value());
	}
	{
		RendererProject project;
		const ScopedLogCapture log;
		const Ref<Model> model = file.Load(
			project, Json{ { "ImportColliders", false }, { "ImportLights", true }, { "ImportCameras", true } });
		REQUIRE(model != nullptr);
		CHECK(Find(*model, "Crate_BOXCOL").Mesh.IsValid());
		CHECK_FALSE(Find(*model, "Crate_BOXCOL").BoxCollider.has_value());
		CHECK(Find(*model, "Lamp").PointLight.has_value());
		CHECK_FALSE(Find(*model, "Broken").PointLight.has_value());
		REQUIRE(Find(*model, "View").Camera.has_value());
		CHECK_FALSE(Find(*model, "View").Camera->Primary);
		CHECK_FALSE(Find(*model, "NoView").Camera.has_value());
		CHECK(Count(log, "negative or not finite") == 1);
		CHECK(Count(log, "describes no view") == 1);
	}
	{
		RendererProject project;
		CHECK(file.Load(project, Json{ { "ImportLights", 3 } }) == nullptr);
	}
}
