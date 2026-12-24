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
			const Json& nodes = Gltf.Document["nodes"];
			std::set<size_t> children;
			for (const Json& node : nodes)
			{
				for (const Json& child : node.value("children", Json::array()))
				{
					children.insert(child.get<size_t>());
				}
			}
			Json scene = Json::array();
			for (size_t index = 0; index < nodes.size(); ++index)
			{
				if (!children.contains(index))
				{
					scene.push_back(index);
				}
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
	file.Node("Ball_SPHERECOL.001", crate);                            // as a tool makes a second one unique
	file.Node("Post_CAPSULECOL2", tall);                               // as another one does
	file.Node("Stump_CAPSULECOL", file.Box({ 0, 0, 0 }, { 1, 1, 1 })); // too short for a straight part
	file.Node("Sheet_BOXCOL", flat);
	file.Node("Plain_col", crate);
	file.Node("Other_BOXCOL.", crate);
	file.Node("Third_BOXCOL_2", crate);
	file.Node("42", crate);
	file.Node("Empty_BOXCOL");
	RendererProject project;
	const ScopedLogCapture log;
	const Ref<Model> model = file.Load(project);
	REQUIRE(model != nullptr);
	CHECK(Count(log, "'Empty_BOXCOL' is named as a collider but has no mesh") == 1);

	for (const ModelNode& node : model->GetNodes())
	{
		const bool plain = node.Name == "Plain_col" || node.Name == "Other_BOXCOL." || node.Name == "Third_BOXCOL_2"
			|| node.Name == "42";
		CHECK(node.Mesh.IsValid() == plain); // the names are exact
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
	const CapsuleColliderComponent& capsule = *Find(*model, "Post_CAPSULECOL2").CapsuleCollider;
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

// Proxies are often a unit cube that was scaled to size and never "applied" (D-155).
TEST_CASE("Renderer: collider proxies fit with the scale of their node")
{
	Proxies file;
	const int cube = file.Box(glm::vec3(-1.0f), glm::vec3(1.0f));
	file.Node("Rail_CAPSULECOL", cube)["scale"] = { 3.0, 0.2, 0.1 };
	file.Node("Post_CAPSULECOL", cube)["scale"] = { 0.2, -3.0, 0.1 };
	file.Node("Beam_CAPSULECOL", cube)["scale"] = { 0.2, 0.1, 3.0 };
	file.Node("Ball_SPHERECOL", cube)["scale"] = { 3.0, 0.2, 0.1 };
	file.Node("Nothing_CAPSULECOL", cube)["scale"] = { 0.0, 0.0, 0.0 };
	// Flat and in centimetres: a millimetre thick all the same.
	file.Node("Sheet_BOXCOL", file.Box({ -100, 0, -100 }, { 100, 0, 100 }))["scale"] = { 0.01, 0.01, 0.01 };
	RendererProject project;
	const Ref<Model> model = file.Load(project);
	REQUIRE(model != nullptr);
	World world(project.Types.Registry);
	REQUIRE(ModelUtils::Instantiate(world, *model).HasValue());
	world.DestroyEntity(world.FindEntityByName("Nothing_CAPSULECOL")); // has no shape to collide with
	float x = 0.0f;
	for (const std::string_view name :
	     { "Rail_CAPSULECOL", "Post_CAPSULECOL", "Beam_CAPSULECOL", "Ball_SPHERECOL", "Sheet_BOXCOL" })
	{
		// One after the other, out of each other's way.
		world.FindEntityByName(name).GetComponent<TransformComponent>().Translation.x = x;
		x += 20.0f;
	}
	REQUIRE(world.GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
	REQUIRE(AttachPhysics(world, { {}, &project.Assets }).HasValue());
	world.Tick(TimeStep(1.0f / 60.0f));
	CHECK(PhysicsWorld::Find(world)->GetProblems().empty());
	// How far the shape at `x` reaches from its middle in a direction.
	const auto reach = [&world](float x, const glm::vec3& direction) {
		const std::optional<RayHit> hit =
			PhysicsWorld::Find(world)->Raycast(glm::vec3(x, 0.0f, 0.0f) + 9.0f * direction, -direction, 9.0f);
		return hit ? 9.0f - hit->Distance : 0.0f;
	};
	const float thick = std::sqrt(0.2f * 0.2f + 0.1f * 0.1f);
	const glm::vec3 alongX(1.0f, 0.0f, 0.0f);
	const glm::vec3 alongY(0.0f, 1.0f, 0.0f);
	const glm::vec3 alongZ(0.0f, 0.0f, 1.0f);
	CHECK(reach(0.0f, alongX) == doctest::Approx(3.0f));
	CHECK(reach(0.0f, alongY) == doctest::Approx(thick));
	CHECK(reach(0.0f, alongZ) == doctest::Approx(thick));
	CHECK(reach(20.0f, alongY) == doctest::Approx(3.0f));
	CHECK(reach(20.0f, alongX) == doctest::Approx(thick));
	CHECK(reach(40.0f, alongZ) == doctest::Approx(3.0f));
	CHECK(reach(40.0f, alongX) == doctest::Approx(thick));
	CHECK(reach(60.0f, alongY) == doctest::Approx(std::sqrt(9.0f + thick * thick)));
	CHECK(reach(80.0f, alongX) == doctest::Approx(1.0f));
	CHECK(reach(80.0f, alongY) == doctest::Approx(0.001f).epsilon(0.01));
}

TEST_CASE("Renderer: colliders of turned, scaled and mirrored nodes are where their meshes are")
{
	Proxies file;
	const glm::vec3 low(-0.5f, 0.0f, -1.0f);
	const glm::vec3 high(1.0f, 0.7f, 2.0f);
	const int crate = file.Box(low, high);
	const Json turn = { 0.18257418583505536, 0.3651483716701107, 0.5477225575051661, 0.7302967433402214 };
	const std::array<std::string_view, 3> names = { "A_BOXCOL", "B_COL", "C_CONVEXCOL" };
	for (const std::string_view name : names)
	{
		Json& node = file.Node(std::string(name), crate);
		node["translation"] = { 0.3, -0.2, 0.5 };
		node["scale"] = { 1.5, 0.8, 0.6 };
	}
	Json& parent = file.Node("Parent");
	parent["rotation"] = turn;
	parent["scale"] = { -1.2, 1.2, 1.2 };
	parent["translation"] = { 1.0, 2.0, 3.0 };
	parent["children"] = { 0, 1, 2 };
	RendererProject project;
	const Ref<Model> model = file.Load(project);
	REQUIRE(model != nullptr);
	for (const std::string_view kept : names)
	{
		CAPTURE(kept);
		World world(project.Types.Registry);
		REQUIRE(ModelUtils::Instantiate(world, *model).HasValue());
		for (const std::string_view name : names)
		{
			if (name != kept)
			{
				world.DestroyEntity(world.FindEntityByName(name));
			}
		}
		REQUIRE(world.GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
		REQUIRE(AttachPhysics(world, { {}, &project.Assets }).HasValue());
		world.Tick(TimeStep(1.0f / 60.0f));
		CHECK(PhysicsWorld::Find(world)->GetProblems().empty());
		const glm::mat4 place = world.FindEntityByName(kept).GetComponent<WorldTransformComponent>().Matrix;
		// Rays onto the middle of each side of the box, whose planes the affine placement keeps.
		for (int axis = 0; axis < 3; ++axis)
		{
			for (const bool upper : { false, true })
			{
				CAPTURE(axis);
				CAPTURE(upper);
				glm::vec3 middle = 0.5f * (low + high);
				middle[axis] = upper ? high[axis] : low[axis];
				glm::vec3 outside = middle;
				outside[axis] += upper ? 1.0f : -1.0f;
				const glm::vec3 from = place * glm::vec4(outside, 1.0f);
				const glm::vec3 to = place * glm::vec4(middle, 1.0f);
				const float distance = glm::distance(from, to);
				const std::optional<RayHit> hit =
					PhysicsWorld::Find(world)->Raycast(from, (to - from) / distance, 2.0f * distance);
				REQUIRE(hit.has_value());
				CHECK(hit->Distance == doctest::Approx(distance).epsilon(0.001));
				CHECK(glm::dot(hit->Normal, (from - to) / distance) > 0.999f);
			}
		}
	}
}

TEST_CASE("Renderer: collider proxies are the shape of a body above them that moves (D-105)")
{
	// A drawn crate with two proxies below it, one of them on its side: the lowest point is 1.5 below the origin.
	const auto drop = [](std::string_view suffix) {
		Proxies file;
		const int box = file.Box({ -0.5f, -0.5f, -0.5f }, { 0.5f, 0.5f, 0.5f });
		const int bar = file.Box({ -1.0f, -0.25f, -0.25f }, { 1.0f, 0.25f, 0.25f });
		Json& post = file.Node("Post" + std::string(suffix), bar);
		post["translation"] = { 0, -0.5, 0 };
		post["rotation"] = { 0, 0, std::sqrt(0.5), std::sqrt(0.5) };
		file.Node("Top" + std::string(suffix), box)["scale"] = { 3.0, 0.5, 3.0 };
		Json& crate = file.Node("Crate", box);
		crate["children"] = { 0, 1 };
		crate["translation"] = { 0, 1.6, 0 };
		auto project = CreateScope<RendererProject>();
		const Ref<Model> model = file.Load(*project);
		REQUIRE(model != nullptr);
		World world(project->Types.Registry);
		REQUIRE(ModelUtils::Instantiate(world, *model).HasValue());
		Entity ground = world.CreateEntity("Ground");
		ground.AddComponent<BoxColliderComponent>().HalfExtents = glm::vec3(10.0f, 0.5f, 10.0f);
		ground.AddComponent<TransformComponent>().Translation.y = -0.5f;
		Entity crateEntity = world.FindEntityByName("Crate");
		crateEntity.AddComponent<RigidBodyComponent>().LockRotation = { true, true, true };
		REQUIRE(world.GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
		REQUIRE(AttachPhysics(world, { {}, &project->Assets }).HasValue());
		for (int tick = 0; tick < 90; ++tick)
		{
			world.Tick(TimeStep(1.0f / 60.0f));
		}
		const std::span<const std::string> problems = PhysicsWorld::Find(world)->GetProblems();
		return std::pair(
			crateEntity.GetComponent<TransformComponent>().Translation.y,
			std::vector<std::string>(problems.begin(), problems.end()));
	};
	for (const std::string_view suffix : { "_BOXCOL", "_CONVEXCOL" })
	{
		CAPTURE(suffix);
		const auto [height, problems] = drop(suffix);
		CHECK(problems.empty());
		CHECK(height == doctest::Approx(1.5f).epsilon(0.02));
	}
	// Triangles enclose nothing that could have a mass: the simulation says that they do not fall.
	CHECK_FALSE(drop("_COL").second.empty());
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
