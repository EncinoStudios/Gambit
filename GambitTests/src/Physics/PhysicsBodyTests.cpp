#include "Physics/PhysicsTestSupport.h"

#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Core/MemoryMount.h"
#include "Gambit/Core/VFS.h"
#include "Gambit/Physics/PhysicsSettings.h"
#include "Gambit/Serialization/SceneSerializer.h"
#include "TestSupport.h"

#include <cmath>
#include <limits>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr float Gravity = 9.81f;

	// Where a ray straight down at (x, z) first hits, or -1000.
	float HeightAt(const PhysicsScene& scene, float x, float z)
	{
		const std::optional<RayHit> hit = scene.Physics().Raycast({ x, 20.0f, z }, { 0.0f, -1.0f, 0.0f }, 100.0f);
		return hit ? hit->Point.y : -1000.0f;
	}

	AssetHandle BuiltinMesh(const AssetManager& assets, std::string_view name)
	{
		for (const AssetHandle handle : assets.ListBuiltinAssets(AssetType::Mesh))
		{
			if (assets.GetPath(handle) == name)
			{
				return handle;
			}
		}
		FAIL("no built-in mesh " << name);
		return {};
	}
}

TEST_CASE("Physics: components, enums and events are reflected")
{
	TypeRegistry& types = PhysicsTestTypes();
	for (const std::string_view name :
	     { "RigidBody", "BoxCollider", "SphereCollider", "CapsuleCollider", "CylinderCollider", "ConvexHullCollider",
	       "MeshCollider", "CharacterController", "FixedJoint", "HingeJoint", "DistanceJoint" })
	{
		CAPTURE(name);
		CHECK(types.FindComponent(name) != nullptr);
	}
	for (const std::string_view name :
	     { "CollisionEnter", "CollisionStay", "CollisionExit", "TriggerEnter", "TriggerExit", "JointBroken" })
	{
		CAPTURE(name);
		CHECK(types.FindEvent(name) != nullptr);
	}
}

TEST_CASE("Physics: components save and load, runtime state is hashed but not saved")
{
	PhysicsScene scene;
	Entity box = scene.Box("Crate", { 1.0f, 2.0f, 3.0f }, { 0.5f, 0.25f, 0.125f });
	auto& body = box.GetComponent<RigidBodyComponent>();
	body.LockRotation.Y = true;
	body.LinearVelocity = { 1.0f, 0.0f, 0.0f };
	body.Layer = "Default";
	box.AddComponent<ConvexHullColliderComponent>().Points = { glm::vec3(0.0f), glm::vec3(1.0f) };
	auto& character = scene.Add("Hero", { 0.0f, 1.0f, 0.0f }).AddComponent<CharacterControllerComponent>();
	character.DesiredVelocity = { 2.0f, 0.0f, 0.0f };

	const uint64_t before = scene.Scene->ComputeStateHash();
	character.IsGrounded = true;
	character.Velocity = { 0.0f, 3.0f, 0.0f };
	CHECK(scene.Scene->ComputeStateHash() != before);

	const Result<std::string> saved = SceneSerializer::Serialize(*scene.Scene, {});
	REQUIRE(saved);
	CHECK(saved->find("DesiredVelocity") != std::string::npos);
	CHECK(saved->find("\"IsGrounded\"") == std::string::npos);

	World loaded(PhysicsTestTypes());
	LoadReport report;
	REQUIRE(SceneSerializer::Deserialize(loaded, *saved, "test", report));
	const Result<std::string> again = SceneSerializer::Serialize(loaded, {});
	REQUIRE(again);
	CHECK(*again == *saved);
}

TEST_CASE("Physics: a falling body follows the integration of gravity")
{
	PhysicsScene scene;
	Entity ball = scene.Sphere("Ball", { 0.0f, 100.0f, 0.0f }, 0.5f);
	ball.GetComponent<RigidBodyComponent>().LinearDamping = 0.0f;
	const int ticks = 60;
	scene.Tick(ticks);

	// Velocity is integrated first, then position: after n steps the fall is g dt² n (n + 1) / 2.
	const float fallen = Gravity * PhysicsDelta * PhysicsDelta * ticks * (ticks + 1) / 2.0f;
	CHECK(Position(ball).y == doctest::Approx(100.0f - fallen).epsilon(1.0e-4));
	CHECK(
		ball.GetComponent<RigidBodyComponent>().LinearVelocity.y
		== doctest::Approx(-Gravity * ticks * PhysicsDelta).epsilon(1.0e-4));
}

TEST_CASE("Physics: a body dropped on the floor lands after the fall time and comes to rest")
{
	PhysicsScene scene;
	scene.Floor();
	Entity ball = scene.Sphere("Ball", { 0.0f, 10.5f, 0.0f }, 0.5f); // 10 m of free fall
	ball.GetComponent<RigidBodyComponent>().LinearDamping = 0.0f;

	int landing = 0;
	for (int tick = 1; tick <= 120 && landing == 0; ++tick)
	{
		scene.Tick();
		if (!scene.Events<CollisionEnterEvent>().empty())
		{
			landing = tick;
		}
	}
	const float expected = std::sqrt(2.0f * 10.0f / Gravity) / PhysicsDelta; // 85.7 ticks
	CHECK(std::abs(static_cast<float>(landing) - expected) <= 2.0f);

	scene.Tick(120);
	CHECK(Position(ball).y == doctest::Approx(0.5f).epsilon(0.03));
	CHECK_FALSE(scene.Physics().IsAwake(ball.GetUUID()));
}

TEST_CASE("Physics: restitution gives the bounce its height")
{
	const auto rebound = [](float restitution) {
		PhysicsScene scene;
		Entity floor = scene.Floor();
		floor.GetComponent<RigidBodyComponent>().Restitution = 0.0f;
		Entity ball = scene.Sphere("Ball", { 0.0f, 5.5f, 0.0f }, 0.5f);
		auto& body = ball.GetComponent<RigidBodyComponent>();
		body.Restitution = restitution; // the larger of the two counts
		body.LinearDamping = 0.0f;
		float highest = 0.0f;
		bool bounced = false;
		for (int tick = 0; tick < 180; ++tick)
		{
			scene.Tick();
			bounced = bounced || body.LinearVelocity.y > 0.5f;
			if (bounced)
			{
				highest = std::max(highest, Position(ball).y - 0.5f);
			}
		}
		return highest;
	};
	// e² times the drop of 5 m.
	CHECK(rebound(0.8f) == doctest::Approx(3.2f).epsilon(0.08));
	CHECK(rebound(0.5f) == doctest::Approx(1.25f).epsilon(0.1));
	CHECK(rebound(0.0f) < 0.05f);
}

TEST_CASE("Physics: every collider type has its shape, offset, rotation and scale")
{
	PhysicsScene scene;

	Entity box = scene.Add("Box", { 0.0f, 0.0f, 0.0f });
	auto& boxShape = box.AddComponent<BoxColliderComponent>();
	boxShape.HalfExtents = { 0.5f, 0.25f, 0.5f };
	boxShape.Offset = { 0.0f, 1.0f, 0.0f };
	box.GetComponent<TransformComponent>().Scale = { 2.0f, 2.0f, 2.0f };

	Entity sphere = scene.Add("Sphere", { 5.0f, 0.0f, 0.0f });
	sphere.AddComponent<SphereColliderComponent>().Radius = 0.5f;
	sphere.GetComponent<TransformComponent>().Scale = { 1.0f, 3.0f, 2.0f }; // the largest axis

	Entity capsule = scene.Add("Capsule", { 10.0f, 0.0f, 0.0f });
	auto& capsuleShape = capsule.AddComponent<CapsuleColliderComponent>();
	capsuleShape.Radius = 0.5f;
	capsuleShape.HalfHeight = 1.0f;

	Entity cylinder = scene.Add("Cylinder", { 15.0f, 0.0f, 0.0f });
	auto& cylinderShape = cylinder.AddComponent<CylinderColliderComponent>();
	cylinderShape.Radius = 2.0f;
	cylinderShape.HalfHeight = 0.25f;
	// Lying on its side: 2 m high now.
	cylinderShape.Rotation = glm::quat(0.7071068f, 0.7071068f, 0.0f, 0.0f);

	Entity hull = scene.Add("Hull", { 20.0f, 0.0f, 0.0f });
	hull.AddComponent<ConvexHullColliderComponent>().Points = {
		{ -1.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, -1.0f }, { -1.0f, 0.0f, 1.0f },
		{ 1.0f, 0.0f, 1.0f },   { 0.0f, 1.5f, 0.0f },
	};
	scene.Tick();

	CHECK(scene.Physics().GetBodyCount() == 5);
	CHECK(scene.Physics().GetProblems().empty());
	CHECK(HeightAt(scene, 0.0f, 0.0f) == doctest::Approx(2.5f)); // (1 + 0.25) * 2
	CHECK(HeightAt(scene, 0.9f, 0.9f) == doctest::Approx(2.5f)); // the half extent 0.5 * 2
	CHECK(HeightAt(scene, 1.1f, 0.0f) == -1000.0f);
	CHECK(HeightAt(scene, 5.0f, 0.0f) == doctest::Approx(1.5f));  // 0.5 * 3
	CHECK(HeightAt(scene, 10.0f, 0.0f) == doctest::Approx(1.5f)); // 1 + 0.5
	CHECK(HeightAt(scene, 15.0f, 0.0f) == doctest::Approx(2.0f).epsilon(0.01));
	CHECK(HeightAt(scene, 20.0f, 0.0f) == doctest::Approx(1.5f).epsilon(0.05));
	// Entities without a RigidBody are static.
	scene.Tick(30);
	CHECK(Position(box) == glm::vec3(0.0f));
}

TEST_CASE("Physics: hull and mesh colliders load their mesh without a GPU")
{
	const auto vfs = CreateRef<VFS>();
	REQUIRE(vfs->Mount("", CreateRef<MemoryMount>()));
	AssetManager assets(vfs, { "Assets" }, PhysicsTestTypes());
	PhysicsSetup setup;
	setup.Assets = &assets;
	PhysicsScene scene(setup);
	const AssetHandle cube = BuiltinMesh(assets, "builtin:Meshes/Cube");

	Entity ground = scene.Add("Ground", { 0.0f, -1.0f, 0.0f });
	ground.AddComponent<MeshColliderComponent>().Mesh = cube;
	ground.GetComponent<TransformComponent>().Scale = { 10.0f, 2.0f, 10.0f };
	ground.AddComponent<RigidBodyComponent>().Type = BodyType::Static;

	Entity crate = scene.Add("Crate", { 0.0f, 3.0f, 0.0f });
	crate.AddComponent<ConvexHullColliderComponent>().Mesh = cube;
	crate.AddComponent<RigidBodyComponent>();
	scene.Tick(120);

	CHECK(scene.Physics().GetProblems().empty());
	CHECK(Position(crate).y == doctest::Approx(0.5f).epsilon(0.03));
}

TEST_CASE("Physics: colliders of children without a body make one compound body")
{
	PhysicsScene scene;
	scene.Floor();
	// A dumbbell along X: two spheres, the body itself has no collider.
	Entity bar = scene.Add("Bar", { 0.0f, 3.0f, 0.0f });
	bar.AddComponent<RigidBodyComponent>();
	for (const float x : { -2.0f, 2.0f })
	{
		Entity end = scene.Add("End", { x, 0.0f, 0.0f });
		end.AddComponent<SphereColliderComponent>().Radius = 0.5f;
		REQUIRE(scene.Scene->SetParent(end, bar));
	}
	scene.Tick();
	CHECK(scene.Physics().GetBodyCount() == 2);
	const std::optional<RayHit> hit = scene.Physics().Raycast({ 2.0f, 10.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, 20.0f);
	REQUIRE(hit);
	CHECK(hit->Entity == bar.GetUUID());
	// Nothing between the two ends: the ray reaches the floor.
	CHECK(HeightAt(scene, 0.0f, 0.0f) == doctest::Approx(0.0f));

	scene.Tick(180);
	CHECK(Position(bar).y == doctest::Approx(0.5f).epsilon(0.03));

	SUBCASE("a child's body of its own leaves the compound")
	{
		Entity end = scene.Scene->GetChildren(bar).front();
		end.AddComponent<RigidBodyComponent>();
		scene.Tick();
		CHECK(scene.Physics().GetBodyCount() == 3);
	}
}

TEST_CASE("Physics: the transform of a body under a parent is written in the parent's space")
{
	PhysicsScene scene;
	scene.Floor();
	Entity parent = scene.Add("Parent", { 10.0f, 2.0f, -5.0f });
	// A quarter turn about Y.
	parent.GetComponent<TransformComponent>().Rotation = glm::quat(0.7071068f, 0.0f, 0.7071068f, 0.0f);
	Entity box = scene.Box("Child", { 1.0f, 1.0f, 0.0f }, { 0.5f, 0.5f, 0.5f });
	REQUIRE(scene.Scene->SetParent(box, parent));
	scene.Tick(180);

	const glm::mat4 world = scene.Scene->ComputeWorldTransform(box);
	// Local +X is world -Z under that parent; it fell straight down from there onto the floor.
	CHECK(world[3].x == doctest::Approx(10.0f).epsilon(1.0e-3));
	CHECK(world[3].z == doctest::Approx(-6.0f).epsilon(1.0e-3));
	CHECK(world[3].y == doctest::Approx(0.5f).epsilon(0.03));
	CHECK(Position(box).y == doctest::Approx(-1.5f).epsilon(0.02));

	SUBCASE("moving the parent takes the child along")
	{
		parent.GetComponent<TransformComponent>().Translation.y += 3.0f;
		scene.Tick();
		CHECK(scene.Scene->ComputeWorldTransform(box)[3].y > 3.0f);
	}
}

TEST_CASE("Physics: gameplay changes to components are applied before the step")
{
	PhysicsScene scene;
	Entity floor = scene.Floor();
	Entity box = scene.Box("Box", { 0.0f, 0.5f, 0.0f }, { 0.5f, 0.5f, 0.5f });
	auto& body = box.GetComponent<RigidBodyComponent>();
	scene.Tick(90);
	REQUIRE_FALSE(scene.Physics().IsAwake(box.GetUUID()));

	SUBCASE("a velocity wakes and moves")
	{
		body.LinearVelocity = { 0.0f, 5.0f, 0.0f };
		scene.Tick();
		CHECK(Position(box).y == doctest::Approx(0.5f + (5.0f - Gravity * PhysicsDelta) * PhysicsDelta).epsilon(0.01));
	}
	SUBCASE("a transform teleports and wakes")
	{
		box.GetComponent<TransformComponent>().Translation = { 4.0f, 8.0f, 0.0f };
		scene.Tick();
		CHECK(Position(box).x == doctest::Approx(4.0f));
		CHECK(Position(box).y == doctest::Approx(8.0f).epsilon(0.001));
		CHECK(body.LinearVelocity.y < 0.0f);
	}
	SUBCASE("a new size rebuilds the shape")
	{
		box.GetComponent<BoxColliderComponent>().HalfExtents = { 0.5f, 1.5f, 0.5f };
		scene.Tick(120);
		CHECK(Position(box).y == doctest::Approx(1.5f).epsilon(0.05));
	}
	SUBCASE("removing the floor lets the sleeper fall")
	{
		scene.Scene->DestroyEntity(floor);
		scene.Tick(30);
		CHECK(Position(box).y < 0.0f);
	}
	SUBCASE("moving the floor away lets the sleeper fall")
	{
		floor.GetComponent<TransformComponent>().Translation.x = 500.0f;
		scene.Tick(30);
		CHECK(Position(box).y < 0.0f);
	}
	SUBCASE("static stays where it is and dynamic falls again")
	{
		body.Type = BodyType::Static;
		box.GetComponent<TransformComponent>().Translation.y = 5.0f;
		scene.Tick(10);
		CHECK(Position(box).y == 5.0f);
		body.Type = BodyType::Dynamic;
		scene.Tick(10);
		CHECK(Position(box).y < 5.0f);
	}
	SUBCASE("gravity and its factor")
	{
		body.GravityFactor = -1.0f;
		scene.Tick(10);
		CHECK(Position(box).y > 0.6f);
	}
}

TEST_CASE("Physics: a kinematic body follows its transform with a velocity and pushes what it meets")
{
	PhysicsScene scene;
	Entity platform = scene.Box("Platform", { 0.0f, 0.0f, 0.0f }, { 2.0f, 0.25f, 2.0f }, BodyType::Kinematic);
	Entity box = scene.Box("Box", { 0.0f, 0.75f, 0.0f }, { 0.5f, 0.5f, 0.5f });
	auto& platformBody = platform.GetComponent<RigidBodyComponent>();
	scene.Tick(10);

	for (int i = 0; i < 60; ++i)
	{
		platform.GetComponent<TransformComponent>().Translation.y += PhysicsDelta; // 1 m/s
		scene.Tick();
	}
	CHECK(platformBody.LinearVelocity.y == doctest::Approx(1.0f).epsilon(0.001));
	CHECK(Position(platform).y == doctest::Approx(1.0f).epsilon(0.001));
	CHECK(Position(box).y == doctest::Approx(1.75f).epsilon(0.03));

	// It stops when the transform stops, and the velocity it was authored with returns.
	scene.Tick(2);
	CHECK(platformBody.LinearVelocity == glm::vec3(0.0f));
	CHECK(Position(platform).y == doctest::Approx(1.0f).epsilon(0.001));

	// A velocity of its own moves it too, and gravity never does.
	platformBody.LinearVelocity = { 2.0f, 0.0f, 0.0f };
	scene.Tick(30);
	CHECK(Position(platform).x == doctest::Approx(1.0f).epsilon(0.001));
	CHECK(Position(platform).y == doctest::Approx(1.0f).epsilon(0.001));
}

TEST_CASE("Physics: locked axes, mass, forces and impulses")
{
	PhysicsSettings settings;
	settings.Gravity = glm::vec3(0.0f);
	PhysicsSetup setup;
	setup.Settings = settings;
	PhysicsScene scene(setup);
	const auto make = [&scene](std::string_view name, float x, float mass) {
		Entity box = scene.Box(name, { x, 0.0f, 0.0f }, { 0.5f, 0.5f, 0.5f });
		auto& body = box.GetComponent<RigidBodyComponent>();
		body.Mass = mass;
		body.LinearDamping = 0.0f;
		return box;
	};
	Entity light = make("Light", 0.0f, 2.0f);
	Entity heavy = make("Heavy", 5.0f, 8.0f);
	Entity fromDensity = make("Density", 10.0f, 0.0f); // one cubic metre of water: 1000 kg
	Entity locked = make("Locked", 15.0f, 2.0f);
	locked.GetComponent<RigidBodyComponent>().LockTranslation.X = true;
	scene.Tick();

	PhysicsCommands& commands = scene.Physics().GetCommands();
	for (const Entity& box : { light, heavy, fromDensity, locked })
	{
		CHECK(commands.AddImpulse(box.GetUUID(), { 40.0f, 40.0f, 0.0f }));
	}
	scene.Tick();
	CHECK(light.GetComponent<RigidBodyComponent>().LinearVelocity.x == doctest::Approx(20.0f));
	CHECK(heavy.GetComponent<RigidBodyComponent>().LinearVelocity.x == doctest::Approx(5.0f));
	CHECK(fromDensity.GetComponent<RigidBodyComponent>().LinearVelocity.x == doctest::Approx(0.04f));
	CHECK(locked.GetComponent<RigidBodyComponent>().LinearVelocity.x == 0.0f);
	CHECK(locked.GetComponent<RigidBodyComponent>().LinearVelocity.y == doctest::Approx(20.0f));

	// A force acts for one step: F dt / m.
	CHECK(commands.AddForce(heavy.GetUUID(), { 0.0f, 0.0f, 480.0f }));
	scene.Tick(2);
	CHECK(heavy.GetComponent<RigidBodyComponent>().LinearVelocity.z == doctest::Approx(1.0f));

	// An impulse off the centre turns as well; a torque turns only.
	CHECK(commands.AddImpulse(light.GetUUID(), { 0.0f, 0.0f, 1.0f }, Position(light) + glm::vec3(0.5f, 0.0f, 0.0f)));
	CHECK(commands.AddAngularImpulse(fromDensity.GetUUID(), { 0.0f, 100.0f, 0.0f }));
	CHECK(commands.AddTorque(heavy.GetUUID(), { 0.0f, 100.0f, 0.0f }));
	scene.Tick();
	CHECK(light.GetComponent<RigidBodyComponent>().AngularVelocity.y < 0.0f);
	CHECK(fromDensity.GetComponent<RigidBodyComponent>().AngularVelocity.y > 0.0f);
	CHECK(heavy.GetComponent<RigidBodyComponent>().AngularVelocity.y > 0.0f);

	CHECK_FALSE(commands.AddForce(light.GetUUID(), { std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f }));
	CHECK(commands.GetPending().empty());
}

TEST_CASE("Physics: forces have no limit of their own, only the speed they give")
{
	const ScopedLogCapture capture;
	PhysicsSetup setup;
	setup.Settings.Gravity = glm::vec3(0.0f);
	PhysicsScene scene(setup);
	PhysicsCommands& commands = scene.Physics().GetCommands();

	// A cube of 5 m weighs 125 tonnes at the default density: 10 m/s take 1.25e6 N s.
	Entity giant = scene.Box("Giant", { 0.0f, 0.0f, 0.0f }, { 2.5f, 2.5f, 2.5f });
	giant.GetComponent<RigidBodyComponent>().LinearDamping = 0.0f;
	scene.Tick();
	CHECK(commands.AddImpulse(giant.GetUUID(), { 1.25e6f, 0.0f, 0.0f }));
	scene.Tick();
	CHECK(giant.GetComponent<RigidBodyComponent>().LinearVelocity.x == doctest::Approx(10.0f));
	CHECK(commands.AddForce(giant.GetUUID(), { 0.0f, 7.5e7f, 0.0f }));
	scene.Tick();
	CHECK(giant.GetComponent<RigidBodyComponent>().LinearVelocity.y == doctest::Approx(10.0f));

	// Whatever is finite keeps its direction and ends at Jolt's speed limit.
	constexpr float Largest = std::numeric_limits<float>::max();
	for (const float size : { 1.0e9f, 1.0e20f, Largest })
	{
		CAPTURE(size);
		Entity box = scene.Box("Box", { 0.0f, 100.0f, 0.0f }, { 0.5f, 0.5f, 0.5f });
		auto& body = box.GetComponent<RigidBodyComponent>();
		scene.Tick();
		SUBCASE("impulses")
		{
			CHECK(commands.AddImpulse(box.GetUUID(), { size, size, 0.0f }));
			CHECK(commands.AddImpulse(box.GetUUID(), { size, size, 0.0f }));
			CHECK(commands.AddAngularImpulse(box.GetUUID(), { 0.0f, 0.0f, size }));
		}
		SUBCASE("forces")
		{
			CHECK(commands.AddForce(box.GetUUID(), { size, size, 0.0f }));
			CHECK(commands.AddForce(box.GetUUID(), { size, size, 0.0f }));
			CHECK(commands.AddTorque(box.GetUUID(), { 0.0f, 0.0f, size }));
		}
		SUBCASE("at a point")
		{
			CHECK(commands.AddForce(box.GetUUID(), { size, size, 0.0f }, glm::vec3(0.0f, -1.0e6f, 0.0f)));
			CHECK(commands.AddImpulse(box.GetUUID(), { size, size, 0.0f }, glm::vec3(0.0f, -1.0e6f, 0.0f)));
		}
		scene.Tick();
		CHECK(glm::length(body.LinearVelocity) == doctest::Approx(500.0f).epsilon(0.01));
		CHECK(body.LinearVelocity.x == doctest::Approx(body.LinearVelocity.y));
		CHECK(body.AngularVelocity.z > 10.0f);
		scene.Scene->DestroyEntity(box);
	}

	// Opposite ones cancel out, and what pushes along a locked axis does not weaken the rest.
	Entity still = scene.Box("Still", { 50.0f, 0.0f, 0.0f }, { 0.5f, 0.5f, 0.5f });
	still.GetComponent<RigidBodyComponent>().LockTranslation.X = true;
	still.GetComponent<RigidBodyComponent>().LockRotation = { true, true, true };
	scene.Tick();
	CHECK(commands.AddImpulse(still.GetUUID(), { Largest, 1.0e12f, 0.0f }));
	CHECK(commands.AddImpulse(still.GetUUID(), { Largest, -1.0e12f, 1000.0f }));
	CHECK(commands.AddTorque(still.GetUUID(), { Largest, Largest, Largest }));
	scene.Tick();
	CHECK(still.GetComponent<RigidBodyComponent>().LinearVelocity.x == 0.0f);
	CHECK(still.GetComponent<RigidBodyComponent>().LinearVelocity.y == 0.0f);
	CHECK(still.GetComponent<RigidBodyComponent>().LinearVelocity.z == doctest::Approx(1.0f).epsilon(0.01));
	CHECK(still.GetComponent<RigidBodyComponent>().AngularVelocity == glm::vec3(0.0f));
	for (const LogEntry& entry : capture.GetEntries())
	{
		CHECK_MESSAGE(entry.Message.find("Jolt") == std::string::npos, entry.Message);
	}
}

TEST_CASE("Physics: moving a child collider reshapes its body")
{
	PhysicsScene scene;
	Entity table = scene.Box("Table", { 0.0f, 0.0f, 0.0f }, { 0.5f, 0.5f, 0.5f }, BodyType::Static);
	Entity bracket = scene.Add("Bracket", { 0.0f, 0.0f, 0.0f }); // only a place in the hierarchy
	Entity arm = scene.Add("Arm", { 2.0f, 0.0f, 0.0f });
	arm.AddComponent<BoxColliderComponent>().HalfExtents = { 0.25f, 0.25f, 0.25f };
	REQUIRE(scene.Scene->SetParent(bracket, table));
	REQUIRE(scene.Scene->SetParent(arm, bracket));
	const auto isAt = [&scene](float x) {
		return scene.Physics().Raycast({ x, 5.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, 10.0f).has_value();
	};
	scene.Tick(3);
	CHECK(isAt(2.0f));
	CHECK(scene.Physics().GetBodyCount() == 1);
	arm.GetComponent<TransformComponent>().Translation.x = 4.0f;
	scene.Tick();
	CHECK_FALSE(isAt(2.0f));
	CHECK(isAt(4.0f));
	bracket.GetComponent<TransformComponent>().Scale.x = 2.0f;
	scene.Tick();
	CHECK_FALSE(isAt(4.0f));
	CHECK(isAt(8.0f));
	arm.GetComponent<BoxColliderComponent>().Offset.x = 1.0f;
	scene.Tick();
	CHECK(isAt(10.0f));
}

TEST_CASE("Physics: a collider below a character makes a body when it leaves it")
{
	PhysicsScene scene;
	Entity hero = scene.Add("Hero", { 0.0f, 1.0f, 0.0f });
	hero.AddComponent<CharacterControllerComponent>();
	Entity hat = scene.Add("Hat", { 0.0f, 2.0f, 0.0f });
	hat.AddComponent<BoxColliderComponent>();
	REQUIRE(scene.Scene->SetParent(hat, hero));
	scene.Tick(2);
	CHECK(scene.Physics().GetBodyCount() == 0);
	REQUIRE(scene.Scene->SetParent(hat, {}));
	scene.Tick();
	CHECK(scene.Physics().GetBodyCount() == 1);
}

TEST_CASE("Physics: a sleeping body stays where it is when the entity above it is moved by physics")
{
	PhysicsScene scene;
	scene.Floor();
	Entity cart = scene.Box("Cart", { 10.0f, 5.0f, 0.0f }, { 0.5f, 0.5f, 0.5f }, BodyType::Kinematic);
	Entity box = scene.Box("Box", { -10.0f, -4.5f, 0.0f }, { 0.5f, 0.5f, 0.5f }); // on the floor
	REQUIRE(scene.Scene->SetParent(box, cart));
	scene.Tick(120);
	REQUIRE_FALSE(scene.Physics().IsAwake(box.GetUUID()));
	cart.GetComponent<RigidBodyComponent>().LinearVelocity = { 0.0f, 0.0f, 2.0f };
	scene.Tick(60);
	CHECK(Position(cart).z == doctest::Approx(2.0f).epsilon(0.001));
	CHECK(Position(box).z == doctest::Approx(-2.0f).epsilon(0.001));
	CHECK_FALSE(scene.Physics().IsAwake(box.GetUUID()));
}

TEST_CASE("Physics: a kinematic body goes on after a move that its velocity would have made")
{
	PhysicsScene scene;
	Entity lift = scene.Box("Lift", { 0.0f, 0.0f, 0.0f }, { 0.5f, 0.5f, 0.5f }, BodyType::Kinematic);
	auto& body = lift.GetComponent<RigidBodyComponent>();
	scene.Tick();
	// The velocity of the move is the one the body has anyway, so nothing about its components tells the two apart.
	const float speed = 0.25f / PhysicsDelta;
	body.LinearVelocity = { speed, 0.0f, 0.0f };
	lift.GetComponent<TransformComponent>().Translation.x = 0.25f;
	scene.Tick();
	CHECK(body.LinearVelocity.x == speed);
	CHECK(Position(lift).x == 0.25f);
	scene.Tick();
	CHECK(Position(lift).x == doctest::Approx(0.5f));
}

TEST_CASE("Physics: a body that had no room is made when there is some")
{
	const ScopedLogCapture capture;
	PhysicsSetup setup;
	setup.Settings.MaxBodies = 2;
	PhysicsScene scene(setup);
	std::vector<Entity> spheres;
	for (int index = 0; index < 4; ++index)
	{
		spheres.push_back(scene.Sphere("Sphere", { 5.0f * static_cast<float>(index), 0.0f, 0.0f }, 0.5f));
	}
	const auto withBody = [&] {
		std::vector<Entity> found;
		std::ranges::copy_if(spheres, std::back_inserter(found), [&](Entity entity) {
			return entity.IsValid() && scene.Physics().IsAwake(entity.GetUUID());
		});
		return found;
	};
	scene.Tick(3);
	const std::vector<Entity> first = withBody(); // which ones is up to their UUIDs
	REQUIRE(first.size() == 2);
	CHECK(scene.Physics().GetProblems().size() == 2);
	scene.Scene->DestroyEntity(first[0]);
	scene.Tick(3);
	const std::vector<Entity> second = withBody();
	REQUIRE(second.size() == 2);
	CHECK(std::ranges::find(second, first[1]) != second.end());
}

TEST_CASE("Physics: problems are counted up to a limit and copied with the world")
{
	const ScopedLogCapture capture;
	PhysicsScene scene;
	for (int index = 0; index < 150; ++index)
	{
		scene.Sphere(std::format("Bad{}", index), glm::vec3(0.0f), -1.0f);
	}
	scene.Tick(2);
	CHECK(scene.Scene->GetProblems().size() == 100);
	CHECK(scene.Scene->GetProblems() == World::Copy(*scene.Scene)->GetProblems());
	size_t errors = 0;
	for (const LogEntry& entry : capture.GetEntries())
	{
		errors += entry.Level == LogLevel::Error ? 1 : 0;
	}
	CHECK(errors == 101); // the last one says that there are more
	scene.Scene->BeginSimulation(1);
	CHECK(scene.Scene->GetProblems().empty());
}

TEST_CASE("Physics: a dynamic body that can only be kinematic is made once, not every tick")
{
	const ScopedLogCapture capture;
	PhysicsScene scene;
	Entity base = scene.Box("Base", { 0.0f, 0.0f, 0.0f }, { 2.0f, 0.5f, 2.0f });
	base.GetComponent<RigidBodyComponent>().LockTranslation = { true, true, true };
	base.GetComponent<RigidBodyComponent>().LockRotation = { true, true, true };
	Entity box = scene.Box("Box", { 0.0f, 1.0f, 0.0f }, { 0.5f, 0.5f, 0.5f });
	scene.Tick(120);
	// Replacing the base would wake what rests on it.
	CHECK_FALSE(scene.Physics().IsAwake(box.GetUUID()));
	CHECK_FALSE(scene.Physics().IsAwake(base.GetUUID()));
	CHECK(scene.Events<CollisionStayEvent>().empty());
}

TEST_CASE("Physics: a transform and a velocity given to a kinematic body in one tick both count")
{
	PhysicsScene scene;
	Entity lift = scene.Box("Lift", { 0.0f, 0.0f, 0.0f }, { 0.5f, 0.5f, 0.5f }, BodyType::Kinematic);
	auto& body = lift.GetComponent<RigidBodyComponent>();
	scene.Tick(3);
	lift.GetComponent<TransformComponent>().Translation = { 1.0f, 0.0f, 0.0f };
	body.LinearVelocity = { 0.0f, 3.0f, 0.0f };
	scene.Tick();
	CHECK(Position(lift) == glm::vec3(1.0f, 0.0f, 0.0f));
	scene.Tick(60);
	CHECK(body.LinearVelocity == glm::vec3(0.0f, 3.0f, 0.0f));
	CHECK(Position(lift).x == doctest::Approx(1.0f));
	CHECK(Position(lift).y == doctest::Approx(3.0f).epsilon(0.001));
}

TEST_CASE("Physics: sensors report entering and leaving and push nothing")
{
	PhysicsScene scene;
	Entity zone = scene.Box("Zone", { 0.0f, 5.0f, 0.0f }, { 2.0f, 1.0f, 2.0f }, BodyType::Static);
	zone.GetComponent<RigidBodyComponent>().IsSensor = true;
	Entity ball = scene.Sphere("Ball", { 0.0f, 10.0f, 0.0f }, 0.5f);
	ball.GetComponent<RigidBodyComponent>().LinearDamping = 0.0f;
	std::vector<TriggerEnterEvent> entered;
	std::vector<TriggerExitEvent> exited;
	float speedInside = 0.0f;
	for (int tick = 0; tick < 120; ++tick)
	{
		scene.Tick();
		const auto in = scene.Events<TriggerEnterEvent>();
		const auto out = scene.Events<TriggerExitEvent>();
		entered.insert(entered.end(), in.begin(), in.end());
		exited.insert(exited.end(), out.begin(), out.end());
		CHECK(scene.Events<CollisionEnterEvent>().empty());
		speedInside = ball.GetComponent<RigidBodyComponent>().LinearVelocity.y;
	}
	REQUIRE(entered.size() == 1);
	REQUIRE(exited.size() == 1);
	CHECK(entered[0].EntityA == zone.GetUUID()); // the sensor first
	CHECK(entered[0].EntityB == ball.GetUUID());
	CHECK(exited[0].EntityA == zone.GetUUID());
	CHECK(speedInside == doctest::Approx(-Gravity * 2.0f).epsilon(0.001));
}

TEST_CASE("Physics: collision events enter, stay and leave per entity pair, and sleeping is neither")
{
	PhysicsScene scene;
	Entity floor = scene.Floor();
	// Two colliders touch the floor: still one pair.
	Entity table = scene.Add("Table", { 0.0f, 1.0f, 0.0f });
	table.AddComponent<RigidBodyComponent>();
	for (const float x : { -1.0f, 1.0f })
	{
		Entity leg = scene.Add("Leg", { x, 0.0f, 0.0f });
		leg.AddComponent<BoxColliderComponent>().HalfExtents = { 0.2f, 0.5f, 0.2f };
		REQUIRE(scene.Scene->SetParent(leg, table));
	}
	int enters = 0;
	int stays = 0;
	int exits = 0;
	const auto run = [&](int ticks) {
		for (int i = 0; i < ticks; ++i)
		{
			scene.Tick();
			enters += static_cast<int>(scene.Events<CollisionEnterEvent>().size());
			stays += static_cast<int>(scene.Events<CollisionStayEvent>().size());
			exits += static_cast<int>(scene.Events<CollisionExitEvent>().size());
		}
	};

	scene.Tick();
	std::vector<CollisionEnterEvent> first = scene.Events<CollisionEnterEvent>();
	run(5);
	const std::vector<CollisionEnterEvent> later = scene.Events<CollisionEnterEvent>();
	first.insert(first.end(), later.begin(), later.end());
	run(150);
	CHECK(enters == 1);
	CHECK(stays > 0);
	CHECK(exits == 0);
	REQUIRE_FALSE(scene.Physics().IsAwake(table.GetUUID()));
	const int staysAsleep = stays;
	run(30);
	CHECK(stays == staysAsleep);
	CHECK(exits == 0);

	SUBCASE("waking is no new contact")
	{
		scene.Physics().GetCommands().AddImpulse(table.GetUUID(), { 0.001f, 0.0f, 0.0f });
		run(10);
		CHECK(enters == 1);
		CHECK(exits == 0);
		CHECK(stays > staysAsleep);
	}
	SUBCASE("destroying a sleeping body ends its contacts with its UUID")
	{
		const UUID id = table.GetUUID();
		scene.Scene->DestroyEntity(table);
		scene.Tick();
		const auto ended = scene.Events<CollisionExitEvent>();
		REQUIRE(ended.size() == 1);
		CHECK((ended[0].EntityA == id || ended[0].EntityB == id));
	}
	SUBCASE("disabling ends the contact")
	{
		scene.Scene->SetEnabled(floor, false);
		run(1);
		CHECK(exits == 1);
	}
	SUBCASE("removing the colliders ends the contact")
	{
		floor.RemoveComponent<BoxColliderComponent>();
		floor.RemoveComponent<RigidBodyComponent>();
		run(1);
		CHECK(exits == 1);
	}
	SUBCASE("moving the floor from under a sleeper ends the contact")
	{
		floor.GetComponent<TransformComponent>().Translation.x = 300.0f;
		run(3);
		CHECK(exits == 1);
	}
}

TEST_CASE("Physics: the contact point, normal and impulse of an impact")
{
	PhysicsScene scene;
	Entity floor = scene.Floor();
	Entity ball = scene.Sphere("Ball", { 3.0f, 0.51f, 4.0f }, 0.5f); // within reach of the first step
	auto& body = ball.GetComponent<RigidBodyComponent>();
	body.Mass = 2.0f;
	body.LinearVelocity = { 0.0f, -10.0f, 0.0f };
	scene.Tick();
	const auto events = scene.Events<CollisionEnterEvent>();
	REQUIRE(events.size() == 1);
	const CollisionEnterEvent& event = events[0];
	const bool floorFirst = event.EntityA == floor.GetUUID();
	CHECK((floorFirst ? event.EntityB : event.EntityA) == ball.GetUUID());
	CHECK(event.EntityA < event.EntityB);
	CHECK(event.Normal.y == doctest::Approx(floorFirst ? 1.0f : -1.0f));
	CHECK(event.Point.x == doctest::Approx(3.0f).epsilon(0.01));
	CHECK(event.Point.z == doctest::Approx(4.0f).epsilon(0.01));
	// Stopping 2 kg at about 10 m/s takes about 20 Ns.
	CHECK(event.Impulse == doctest::Approx(20.0f).epsilon(0.05));
}

TEST_CASE("Physics: layers that do not collide pass through each other")
{
	PhysicsSetup setup;
	setup.Settings.Layers = { "Default", "Player", "Ghost" };
	setup.Settings.Collisions = { { "Ghost", { "Default" } } };
	REQUIRE(ValidatePhysicsSettings(setup.Settings));
	PhysicsScene scene(setup);
	scene.Floor();
	Entity player = scene.Box("Player", { 0.0f, 0.5f, 0.0f }, { 1.0f, 0.5f, 1.0f }, BodyType::Static);
	player.GetComponent<RigidBodyComponent>().Layer = "Player";
	Entity solid = scene.Box("Solid", { -0.5f, 3.0f, 0.0f }, { 0.4f, 0.4f, 0.4f });
	Entity ghost = scene.Box("Ghost", { 0.5f, 3.0f, 0.0f }, { 0.4f, 0.4f, 0.4f });
	ghost.GetComponent<RigidBodyComponent>().Layer = "Ghost";
	scene.Tick(120);
	CHECK(Position(solid).y == doctest::Approx(1.4f).epsilon(0.03));
	CHECK(Position(ghost).y == doctest::Approx(0.4f).epsilon(0.03)); // through the player, onto the floor

	// Queries choose layers with a mask.
	QueryFilter filter;
	filter.LayerMask = 1u << *scene.Physics().FindLayer("Player");
	const std::vector<RayHit> hits =
		scene.Physics().RaycastAll({ 0.0f, 10.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, 20.0f, filter);
	REQUIRE(hits.size() == 1);
	CHECK(hits[0].Entity == player.GetUUID());
	CHECK_FALSE(scene.Physics().FindLayer("Nothing"));
}

TEST_CASE("Physics: settings are validated")
{
	const auto invalid = [](const auto& change) {
		PhysicsSettings settings;
		change(settings);
		return !ValidatePhysicsSettings(settings);
	};
	CHECK(ValidatePhysicsSettings(PhysicsSettings()));
	CHECK(invalid([](PhysicsSettings& s) { s.Layers.clear(); }));
	CHECK(invalid([](PhysicsSettings& s) { s.Layers = { "A", "A" }; }));
	CHECK(invalid([](PhysicsSettings& s) { s.Layers.assign(33, ""); }));
	CHECK(invalid([](PhysicsSettings& s) { s.Collisions = { { "Missing", {} } }; }));
	CHECK(invalid([](PhysicsSettings& s) { s.Collisions = { { "Default", { "Missing" } } }; }));
	CHECK(invalid([](PhysicsSettings& s) { s.Gravity.y = std::numeric_limits<float>::infinity(); }));
	CHECK(invalid([](PhysicsSettings& s) { s.CollisionSteps = 0; }));
	CHECK(invalid([](PhysicsSettings& s) { s.MaxBodies = 0; }));
	CHECK(invalid([](PhysicsSettings& s) { s.MaxContactConstraints = 1u << 30; }));
}

TEST_CASE("Physics: hostile content is reported by name and leaves the rest running")
{
	const ScopedLogCapture capture;
	const float nan = std::numeric_limits<float>::quiet_NaN();
	PhysicsScene scene;
	scene.Floor();
	Entity healthy = scene.Sphere("Healthy", { 0.0f, 2.0f, 0.0f }, 0.5f);

	const auto bad = [&scene](std::string_view name, const auto& change) {
		Entity entity = scene.Box(name, { 10.0f, 2.0f, 0.0f }, { 0.5f, 0.5f, 0.5f });
		change(entity);
	};
	bad("NaNSize", [nan](Entity e) { e.GetComponent<BoxColliderComponent>().HalfExtents.x = nan; });
	bad("ZeroSize", [](Entity e) { e.GetComponent<BoxColliderComponent>().HalfExtents = glm::vec3(0.0f); });
	bad("HugeSize", [](Entity e) { e.GetComponent<BoxColliderComponent>().HalfExtents = glm::vec3(1.0e30f); });
	bad("ZeroScale", [](Entity e) { e.GetComponent<TransformComponent>().Scale = glm::vec3(0.0f); });
	bad("NaNPosition", [nan](Entity e) { e.GetComponent<TransformComponent>().Translation.y = nan; });
	bad("FarAway", [](Entity e) { e.GetComponent<TransformComponent>().Translation.x = 1.0e20f; });
	bad("NaNRotation", [nan](Entity e) { e.GetComponent<BoxColliderComponent>().Rotation.w = nan; });
	Entity flat = scene.Add("FlatHull", { 0.0f, 5.0f, 0.0f });
	flat.AddComponent<ConvexHullColliderComponent>().Points = {
		{ 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 1.0f }
	};
	Entity empty = scene.Add("EmptyHull", { 0.0f, 5.0f, 0.0f });
	empty.AddComponent<ConvexHullColliderComponent>();
	Entity missing = scene.Add("MissingMesh", { 0.0f, 5.0f, 0.0f });
	missing.AddComponent<MeshColliderComponent>().Mesh = UUID(1234567);
	Entity lonely = scene.Add("NoCollider", { 0.0f, 5.0f, 0.0f });
	lonely.AddComponent<RigidBodyComponent>();

	// These make a body all the same.
	Entity odd = scene.Box("OddValues", { -10.0f, 2.0f, 0.0f }, { 0.5f, 0.5f, 0.5f });
	auto& values = odd.GetComponent<RigidBodyComponent>();
	values.Mass = -5.0f;
	values.Friction = nan;
	values.Restitution = 100.0f;
	values.LinearDamping = -1.0f;
	values.GravityFactor = std::numeric_limits<float>::infinity();
	values.LinearVelocity = { nan, 0.0f, 0.0f };
	values.Layer = "NoSuchLayer";
	Entity allLocked = scene.Box("AllLocked", { -15.0f, 2.0f, 0.0f }, { 0.5f, 0.5f, 0.5f });
	allLocked.GetComponent<RigidBodyComponent>().LockTranslation = { true, true, true };
	allLocked.GetComponent<RigidBodyComponent>().LockRotation = { true, true, true };
	scene.Add("BadJoint", { 0.0f, 0.0f, 0.0f }).AddComponent<FixedJointComponent>();
	Entity self = scene.Box("SelfJoint", { -20.0f, 2.0f, 0.0f }, { 0.5f, 0.5f, 0.5f });
	self.AddComponent<FixedJointComponent>().ConnectedEntity = self.GetUUID();
	Entity dangling = scene.Box("DanglingJoint", { -25.0f, 2.0f, 0.0f }, { 0.5f, 0.5f, 0.5f });
	dangling.AddComponent<HingeJointComponent>().ConnectedEntity = UUID(99);

	scene.Tick(5);
	const std::span<const std::string> problems = scene.Physics().GetProblems();
	const auto reported = [&problems](std::string_view name) {
		return std::ranges::count_if(problems, [name](const std::string& problem) {
			return problem.find(std::format("'{}'", name)) != std::string::npos;
		});
	};
	for (const std::string_view name :
	     { "NaNSize", "ZeroSize", "HugeSize", "ZeroScale", "NaNPosition", "FarAway", "NaNRotation", "FlatHull",
	       "EmptyHull", "MissingMesh", "NoCollider", "AllLocked", "BadJoint", "SelfJoint", "DanglingJoint" })
	{
		CAPTURE(name);
		CHECK(reported(name) == 1); // once, not every tick
	}
	CHECK(reported("OddValues") == 2); // the layer and the velocity
	CHECK(capture.Contains(LogLevel::Error, "'FlatHull'"));
	CHECK(Position(healthy).y < 2.0f);
	CHECK(scene.Physics().GetBodyCount() == 6); // floor, healthy, odd, all locked, the two with bad joints
	CHECK(odd.GetComponent<RigidBodyComponent>().LinearVelocity.x == 0.0f);
	CHECK(std::isfinite(Position(odd).y));
	CHECK(Position(allLocked).y == 2.0f);

	// Mending it makes the body.
	scene.Scene->FindEntityByName("ZeroSize").GetComponent<BoxColliderComponent>().HalfExtents = glm::vec3(0.5f);
	scene.Tick();
	CHECK(scene.Physics().GetBodyCount() == 7);
}

TEST_CASE("Physics: the capacity of bodies is reported by the setting's name")
{
	const ScopedLogCapture capture;
	PhysicsSetup setup;
	setup.Settings.MaxBodies = 2;
	PhysicsScene scene(setup);
	for (int i = 0; i < 3; ++i)
	{
		scene.Sphere("Ball", { 2.0f * static_cast<float>(i), 1.0f, 0.0f }, 0.5f);
	}
	scene.Tick(3);
	CHECK(scene.Physics().GetBodyCount() == 2);
	CHECK(capture.Contains(LogLevel::Error, "Physics.MaxBodies"));
}

TEST_CASE("Physics: extreme but finite speeds, forces and sizes never trip Jolt's assertions")
{
	const ScopedLogCapture capture;
	PhysicsScene scene;
	scene.Floor();
	Entity fast = scene.Sphere("Fast", { 0.0f, 5.0f, 0.0f }, 0.5f);
	fast.GetComponent<RigidBodyComponent>().LinearVelocity = { 9.0e5f, 0.0f, 0.0f };
	fast.GetComponent<RigidBodyComponent>().AngularVelocity = { 0.0f, 9.0e5f, 0.0f };
	Entity speck = scene.Box("Speck", { 5.0f, 5.0f, 0.0f }, { 0.001f, 0.001f, 0.001f });
	speck.GetComponent<RigidBodyComponent>().Quality = MotionQuality::LinearCast;
	Entity giant = scene.Box("Giant", { 0.0f, 20000.0f, 0.0f }, { 10000.0f, 10000.0f, 10000.0f });
	Entity mover = scene.Box("Mover", { 20.0f, 5.0f, 0.0f }, { 0.5f, 0.5f, 0.5f }, BodyType::Kinematic);
	scene.Tick();
	PhysicsCommands& commands = scene.Physics().GetCommands();
	commands.AddImpulse(speck.GetUUID(), { 9.0e5f, 9.0e5f, 0.0f });
	commands.AddAngularImpulse(speck.GetUUID(), { 9.0e5f, 0.0f, 0.0f });
	commands.AddForce(fast.GetUUID(), { 9.0e5f, 0.0f, 0.0f }, glm::vec3(9.0e5f));
	commands.AddTorque(fast.GetUUID(), { 9.0e5f, 0.0f, 0.0f });
	fast.GetComponent<RigidBodyComponent>().LinearVelocity = { -9.0e5f, 9.0e5f, 0.0f };
	// Just within, and then beyond, what a kinematic body is driven in one tick: and a half turn.
	mover.GetComponent<TransformComponent>().Translation.x += 8.0f;
	mover.GetComponent<TransformComponent>().Rotation = glm::quat(0.0f, 0.0f, 1.0f, 0.0f);
	scene.Tick(2);
	mover.GetComponent<TransformComponent>().Translation.x += 9.0e5f;
	scene.Tick(30);
	for (const Entity& entity : { fast, speck, giant, mover })
	{
		CHECK(std::isfinite(Position(entity).x));
		CHECK(std::isfinite(Position(entity).y));
	}
	for (const LogEntry& entry : capture.GetEntries())
	{
		CHECK_MESSAGE(entry.Message.find("Jolt") == std::string::npos, entry.Message);
	}
}

TEST_CASE("Physics: locks and motion quality change at runtime")
{
	PhysicsSetup setup;
	setup.Settings.Gravity = glm::vec3(0.0f);
	PhysicsScene scene(setup);
	Entity wall = scene.Box("Wall", { 10.0f, 0.0f, 0.0f }, { 0.05f, 5.0f, 5.0f }, BodyType::Static);
	Entity bullet = scene.Sphere("Bullet", { 0.0f, 0.0f, 0.0f }, 0.1f);
	auto& body = bullet.GetComponent<RigidBodyComponent>();
	body.LinearDamping = 0.0f;
	body.LinearVelocity = { 3.0f, 2.0f, 0.0f };
	scene.Tick(2);

	body.LockTranslation.Y = true;
	scene.Tick();
	const float height = Position(bullet).y;
	scene.Tick(10);
	CHECK(Position(bullet).y == height);
	CHECK(body.LinearVelocity.y == 0.0f);
	CHECK(body.LinearVelocity.x == doctest::Approx(3.0f));

	// 400 m/s passes the 10 cm wall between two steps unless the motion is cast.
	body.Quality = MotionQuality::LinearCast;
	body.LinearVelocity = { 400.0f, 0.0f, 0.0f };
	scene.Tick(5);
	CHECK(Position(bullet).x < 10.0f);
	CHECK(Position(wall).x == 10.0f);
}
