#include "Physics/PhysicsTestSupport.h"

#include "Gambit/ECS/Components/CoreComponents.h"
#include "Gambit/Math/DMath.h"
#include "Gambit/Physics/PhysicsWorld.h"

#include <doctest/doctest.h>

#include <cmath>
#include <functional>
#include <string_view>
#include <vector>

// D-100: the components are the truth. What gameplay writes counts from the next step on, whatever the body did before,
// and what the simulation writes is not taken for a change by gameplay.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	struct Change
	{
		std::string_view Name;
		std::function<void(Entity)> Apply;
	};

	[[nodiscard]] RigidBodyComponent& Body(Entity entity)
	{
		return entity.GetComponent<RigidBodyComponent>();
	}

	// A box that is thrown over the floor and hits a ball; `change` is applied before the first tick or to the
	// sleeping box, which then starts over.
	struct Throw
	{
		PhysicsScene Scene;
		Entity Box;
		Entity Ball;

		Throw(const Change& change, bool late)
		{
			Scene.Floor();
			Box = Scene.Box("Box", glm::vec3(0.0f), { 0.4f, 0.3f, 0.5f });
			Ball = Scene.Sphere("Ball", glm::vec3(0.0f), 0.5f);
			if (late)
			{
				Start();
				Scene.Tick(240);
				REQUIRE_FALSE(Scene.Physics().IsAwake(Box.GetUUID()));
			}
			change.Apply(Box);
			Start();
		}

		void Start()
		{
			for (Entity entity : { Box, Ball })
			{
				auto& transform = entity.GetComponent<TransformComponent>();
				transform.Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
				transform.Translation = entity == Box ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(3.0f, 0.5f, 0.0f);
				Body(entity).LinearVelocity = glm::vec3(0.0f);
				Body(entity).AngularVelocity = glm::vec3(0.0f);
			}
			Body(Box).LinearVelocity = { 6.0f, 1.0f, 0.0f };
		}
	};
}

TEST_CASE(
	"Physics: every field of a body counts the same whether it was set at the start or on a sleeping body"
	* doctest::test_suite("slow"))
{
	const Change changes[] = {
		{ "Mass", [](Entity e) { Body(e).Mass = 5.0f; } },
		{ "LinearDamping", [](Entity e) { Body(e).LinearDamping = 2.0f; } },
		{ "AngularDamping", [](Entity e) { Body(e).AngularDamping = 8.0f; } },
		{ "GravityFactor", [](Entity e) { Body(e).GravityFactor = 0.25f; } },
		{ "Friction", [](Entity e) { Body(e).Friction = 0.02f; } },
		{ "Restitution", [](Entity e) { Body(e).Restitution = 0.8f; } },
		{ "IsSensor", [](Entity e) { Body(e).IsSensor = true; } },
		{ "MotionQuality", [](Entity e) { Body(e).Quality = MotionQuality::LinearCast; } },
		{ "LockTranslation", [](Entity e) { Body(e).LockTranslation.X = true; } },
		{ "LockRotation", [](Entity e) { Body(e).LockRotation = { true, true, true }; } },
		{ "HalfExtents", [](Entity e) { e.GetComponent<BoxColliderComponent>().HalfExtents.y = 0.6f; } },
		{ "Offset", [](Entity e) { e.GetComponent<BoxColliderComponent>().Offset.y = 0.25f; } },
		{ "Rotation", [](Entity e) { e.GetComponent<BoxColliderComponent>().Rotation = { 0.8f, 0.6f, 0.0f, 0.0f }; } },
		{ "Scale", [](Entity e) { e.GetComponent<TransformComponent>().Scale = { 1.5f, 1.0f, 0.5f }; } },
		{ "another collider", [](Entity e) { e.AddComponent<SphereColliderComponent>().Offset.y = 0.5f; } },
	};
	const Change nothing = { "nothing", [](Entity) {} };
	for (const Change& change : changes)
	{
		CAPTURE(change.Name);
		Throw plain(nothing, false);
		Throw early(change, false);
		Throw late(change, true);
		float effect = 0.0f;
		for (int tick = 0; tick < 90; ++tick)
		{
			CAPTURE(tick);
			for (Throw* thrown : { &plain, &early, &late })
			{
				thrown->Scene.Tick();
			}
			REQUIRE(glm::distance(Position(early.Box), Position(late.Box)) < 0.001f);
			REQUIRE(glm::distance(Position(early.Ball), Position(late.Ball)) < 0.001f);
			effect = std::max({ effect, glm::distance(Position(early.Box), Position(plain.Box)),
			                    glm::length(Body(early.Box).AngularVelocity - Body(plain.Box).AngularVelocity) });
		}
		if (change.Name != "MotionQuality") // too slow a throw for that
		{
			CHECK(effect > 0.05f);
		}
	}
}

TEST_CASE("Physics: what gameplay sets and what it adds in the same tick both count")
{
	PhysicsSetup setup;
	setup.Settings.Gravity = glm::vec3(0.0f);
	PhysicsScene scene(setup);
	Entity ball = scene.Sphere("Ball", { 0.0f, 0.0f, 0.0f }, 0.5f);
	Body(ball).Mass = 2.0f;
	Body(ball).LinearDamping = 0.0f;
	Body(ball).AngularDamping = 0.0f;
	scene.Tick(40);
	REQUIRE_FALSE(scene.Physics().IsAwake(ball.GetUUID()));

	Body(ball).LinearVelocity = { 1.0f, 0.0f, 0.0f };
	Body(ball).AngularVelocity = { 0.0f, 3.0f, 0.0f };
	ball.GetComponent<TransformComponent>().Translation = { 10.0f, 0.0f, 0.0f };
	Body(ball).Mass = 4.0f; // counts for the impulse of the same tick
	REQUIRE(scene.Physics().GetCommands().AddImpulse(ball.GetUUID(), { 0.0f, 8.0f, 0.0f }));
	REQUIRE(scene.Physics().GetCommands().AddForce(ball.GetUUID(), { 0.0f, 0.0f, 240.0f }));
	scene.Tick();
	CHECK(Body(ball).LinearVelocity.x == doctest::Approx(1.0f));
	CHECK(Body(ball).LinearVelocity.y == doctest::Approx(2.0f));
	CHECK(Body(ball).LinearVelocity.z == doctest::Approx(1.0f));
	CHECK(Body(ball).AngularVelocity.y == doctest::Approx(3.0f));
	CHECK(Position(ball).x == doctest::Approx(10.0f + PhysicsDelta));
	CHECK(Position(ball).y == doctest::Approx(2.0f * PhysicsDelta));
}

TEST_CASE("Physics: a sleeping body follows its parent that is moved, scaled or replaced")
{
	PhysicsScene scene;
	scene.Floor();
	Entity parent = scene.Add("Parent", { 1.0f, 0.0f, 2.0f });
	parent.GetComponent<TransformComponent>().Rotation = glm::normalize(glm::quat(0.9f, 0.1f, 0.3f, -0.2f));
	Entity other = scene.Add("Other", { 0.0f, 0.0f, 5.0f });
	Entity box = scene.Box("Box", { 3.0f, 0.5f, 0.0f }, glm::vec3(0.5f));
	const auto isAwake = [&] { return scene.Physics().IsAwake(box.GetUUID()); };
	const auto worldPosition = [&] { return glm::vec3(scene.Scene->ComputeWorldTransform(box)[3]); };
	scene.Tick(90);
	REQUIRE_FALSE(isAwake());

	SUBCASE("taken over by another parent where it stands, it stays there")
	{
		// The rounding of its new local transform can wake it, no more than that.
		const glm::vec3 before = worldPosition();
		REQUIRE(scene.Scene->SetParent(box, parent, true));
		scene.Tick(60);
		CHECK_FALSE(isAwake());
		CHECK(glm::distance(worldPosition(), before) < 1.0e-4f);
		SUBCASE("and follows when that is moved")
		{
			parent.GetComponent<TransformComponent>().Translation += glm::vec3(0.0f, 4.0f, 0.0f);
			scene.Tick();
			CHECK(isAwake());
			CHECK(worldPosition().y == doctest::Approx(4.5f).epsilon(0.01));
			scene.Tick(120);
			CHECK(worldPosition().y == doctest::Approx(0.5f).epsilon(0.02));
		}
	}
	SUBCASE("in the space of another parent it is somewhere else")
	{
		REQUIRE(scene.Scene->SetParent(box, other));
		scene.Tick();
		CHECK(isAwake());
		CHECK(worldPosition().z == doctest::Approx(5.0f));
	}
	SUBCASE("the scale of a parent changes its size")
	{
		REQUIRE(scene.Scene->SetParent(box, other, true));
		scene.Tick(60);
		REQUIRE_FALSE(isAwake());
		other.GetComponent<TransformComponent>().Scale = glm::vec3(2.0f);
		scene.Tick(120);
		CHECK(worldPosition().y == doctest::Approx(1.0f).epsilon(0.02));
		CHECK(worldPosition().x == doctest::Approx(6.0f).epsilon(0.02));
	}
}

TEST_CASE("Physics: a disabled body is gone and comes back with its pose and velocities")
{
	PhysicsSetup setup;
	setup.Settings.Gravity = glm::vec3(0.0f);
	PhysicsScene scene(setup);
	Entity ball = scene.Sphere("Ball", glm::vec3(0.0f), 0.5f);
	Body(ball).LinearVelocity = { 2.0f, 0.0f, 0.0f };
	Body(ball).AngularVelocity = { 0.0f, 1.0f, 0.0f };
	Body(ball).LinearDamping = 0.0f;
	scene.Tick(30);
	const glm::vec3 where = Position(ball);
	scene.Scene->SetEnabled(ball, false);
	scene.Tick(30);
	CHECK(scene.Physics().GetBodyCount() == 0);
	CHECK(Position(ball) == where);
	ball.GetComponent<TransformComponent>().Translation.y = 7.0f;
	scene.Scene->SetEnabled(ball, true);
	scene.Tick(30);
	CHECK(Position(ball).x == doctest::Approx(where.x + 1.0f));
	CHECK(Position(ball).y == doctest::Approx(7.0f));
	CHECK(Body(ball).AngularVelocity.y > 0.9f);
}

TEST_CASE("Physics: writing poses into a rotated and scaled hierarchy does not drift" * doctest::test_suite("slow"))
{
	PhysicsSetup setup;
	setup.Settings.Gravity = glm::vec3(0.0f);
	setup.WorkerThreads = 0;
	PhysicsScene free(setup);
	PhysicsScene nested(setup);
	const auto spin = [](Entity entity) {
		Body(entity).LinearVelocity = { 0.02f, -0.01f, 0.015f };
		Body(entity).AngularVelocity = { 0.3f, 1.1f, -0.7f };
		Body(entity).LinearDamping = 0.0f;
		Body(entity).AngularDamping = 0.0f;
		Body(entity).AllowSleeping = false;
	};
	Entity root = nested.Add("Root", { 13.0f, -7.0f, 3.0f });
	root.GetComponent<TransformComponent>().Rotation = glm::normalize(glm::quat(0.7f, 0.3f, -0.5f, 0.2f));
	root.GetComponent<TransformComponent>().Scale = glm::vec3(0.3f);
	Entity middle = nested.Add("Middle", { -2.0f, 5.0f, 1.0f });
	middle.GetComponent<TransformComponent>().Rotation = glm::normalize(glm::quat(0.2f, -0.6f, 0.4f, 0.9f));
	middle.GetComponent<TransformComponent>().Scale = glm::vec3(1.7f);
	REQUIRE(nested.Scene->SetParent(middle, root));
	Entity inside = nested.Add("Inside", { 1.0f, 2.0f, 3.0f });
	inside.AddComponent<SphereColliderComponent>().Radius = 0.5f / 0.51f;
	inside.AddComponent<RigidBodyComponent>();
	REQUIRE(nested.Scene->SetParent(inside, middle));
	spin(inside);

	const glm::mat4 start = nested.Scene->ComputeWorldTransform(inside);
	Entity alone = free.Sphere("Alone", glm::vec3(start[3]), 0.5f);
	const auto worldRotation = [&] {
		return root.GetComponent<TransformComponent>().Rotation * middle.GetComponent<TransformComponent>().Rotation
			* inside.GetComponent<TransformComponent>().Rotation;
	};
	alone.GetComponent<TransformComponent>().Rotation = worldRotation();
	spin(alone);
	Body(alone).Mass = Body(inside).Mass = 1.0f;

	for (int tick = 0; tick < 10000; ++tick)
	{
		free.Tick();
		nested.Tick();
	}
	// The simulation goes on from its own pose, not from the one it wrote: nothing adds up.
	CHECK(glm::distance(glm::vec3(nested.Scene->ComputeWorldTransform(inside)[3]), Position(alone)) < 1.0e-4f);
	const glm::quat rotation = alone.GetComponent<TransformComponent>().Rotation;
	CHECK(std::abs(glm::dot(worldRotation(), rotation)) > 0.99999f);
	CHECK(Body(inside).LinearVelocity == Body(alone).LinearVelocity);
	CHECK(glm::distance(Position(alone), glm::vec3(start[3])) > 4.0f); // it did move
}

TEST_CASE("Physics: a touching pair stays one when a body changes its type, and changes kind with a sensor")
{
	PhysicsScene scene;
	// A table of two colliders on the floor, and a crate on the table: compound against single and static.
	Entity floor = scene.Floor();
	Entity table = scene.Box("Table", { 0.0f, 0.5f, 0.0f }, { 1.0f, 0.5f, 1.0f }, BodyType::Static);
	Entity wing = scene.Add("Wing", { 1.5f, 0.0f, 0.0f });
	wing.AddComponent<BoxColliderComponent>().HalfExtents = { 0.5f, 0.5f, 1.0f };
	REQUIRE(scene.Scene->SetParent(wing, table));
	Entity crate = scene.Box("Crate", { 1.0f, 1.5f, 0.0f }, glm::vec3(0.5f)); // on both parts
	Body(crate).AllowSleeping = false;
	struct Counts
	{
		size_t Enter = 0;
		size_t Exit = 0;
		size_t TriggerEnter = 0;
		size_t TriggerExit = 0;

		[[nodiscard]] bool operator==(const Counts&) const = default;
	};
	const auto run = [&](int ticks) {
		Counts counts;
		for (int tick = 0; tick < ticks; ++tick)
		{
			scene.Tick();
			counts.Enter += scene.Events<CollisionEnterEvent>().size();
			counts.Exit += scene.Events<CollisionExitEvent>().size();
			counts.TriggerEnter += scene.Events<TriggerEnterEvent>().size();
			counts.TriggerExit += scene.Events<TriggerExitEvent>().size();
		}
		return counts;
	};
	CHECK(run(30) == Counts{ .Enter = 1 }); // the table is static: it does not touch the floor

	Body(table).Type = BodyType::Dynamic;
	CHECK(run(30) == Counts{ .Enter = 1 }); // with the floor, once for both parts; the crate touches on
	Body(table).Type = BodyType::Kinematic;
	CHECK(run(30) == Counts{ .Exit = 1 }); // with the floor, which it no longer collides with
	Body(table).Type = BodyType::Static;
	CHECK(run(30) == Counts{});

	Body(crate).GravityFactor = 0.0f;
	Body(table).IsSensor = true;
	const Counts turned = run(1);
	CHECK(turned == Counts{ .Exit = 1, .TriggerEnter = 1 });
	const std::vector<TriggerEnterEvent> entered = scene.Events<TriggerEnterEvent>();
	REQUIRE(entered.size() == 1);
	CHECK(entered[0].EntityA == table.GetUUID());
	CHECK(entered[0].EntityB == crate.GetUUID());
	CHECK(run(30) == Counts{});
	scene.Scene->DestroyEntity(wing); // the crate still touches the other part
	CHECK(run(10) == Counts{});
	scene.Scene->DestroyEntity(table);
	CHECK(run(1) == Counts{ .TriggerExit = 1 });
	const std::vector<TriggerExitEvent> left = scene.Events<TriggerExitEvent>();
	REQUIRE(left.size() == 1);
	CHECK(left[0].EntityB == crate.GetUUID());
	CHECK(floor.IsValid());
}

TEST_CASE("Physics: matching the bodies to the components without a step changes no component")
{
	// What the editor needs to pick and outline colliders in a scene that does not run (T20).
	PhysicsScene scene;
	scene.Floor();
	Entity lift = scene.Box("Lift", { 0.0f, 3.0f, 0.0f }, glm::vec3(0.5f), BodyType::Kinematic);
	Entity ball = scene.Sphere("Ball", { 5.0f, 3.0f, 0.0f }, 0.5f);
	Body(ball).LinearVelocity = { 1.0f, 0.0f, 0.0f };
	scene.Physics().Sync(*scene.Scene);
	lift.GetComponent<TransformComponent>().Translation.x = -4.0f;
	ball.GetComponent<TransformComponent>().Translation.x = 7.0f;
	const RigidBodyComponent liftBody = Body(lift);
	const RigidBodyComponent ballBody = Body(ball);
	scene.Physics().Sync(*scene.Scene);
	CHECK(Body(lift) == liftBody);
	CHECK(Body(ball) == ballBody);
	CHECK(Position(lift) == glm::vec3(-4.0f, 3.0f, 0.0f));
	const auto hits = [&](float x) {
		const auto hit = scene.Physics().Raycast({ x, 10.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, 9.0f);
		return hit ? hit->Entity : UUID();
	};
	CHECK(hits(-4.0f) == lift.GetUUID());
	CHECK(hits(7.0f) == ball.GetUUID());
	CHECK_FALSE(hits(0.0f).IsValid());
}

TEST_CASE("Physics: a kinematic body below an entity that is moved pushes and carries like one that moves itself")
{
	// What a collider on a bone does (T14): animation writes the transform of the entity above it.
	PhysicsScene scene;
	scene.Floor();
	Entity bone = scene.Add("Bone", { 0.0f, 0.5f, 0.0f });
	bone.GetComponent<TransformComponent>().Scale = glm::vec3(2.0f);
	Entity collider = scene.Box("Collider", glm::vec3(0.0f), { 0.5f, 0.25f, 0.5f }, BodyType::Kinematic);
	REQUIRE(scene.Scene->SetParent(collider, bone));
	Entity crate = scene.Box("Crate", { 2.0f, 0.5f, 0.0f }, glm::vec3(0.5f));
	Entity cargo = scene.Box("Cargo", { 0.0f, 1.25f, 0.0f }, glm::vec3(0.25f));
	Body(cargo).Friction = 1.0f;
	scene.Tick(30);
	const float cargoHeight = Position(cargo).y;
	for (int tick = 0; tick < 120; ++tick)
	{
		// Starts and stops gently, 3 m in 2 s.
		const float t = static_cast<float>(tick + 1) / 120.0f;
		bone.GetComponent<TransformComponent>().Translation.x = 3.0f * t * t * (3.0f - 2.0f * t);
		scene.Tick();
	}
	CHECK(Position(collider) == glm::vec3(0.0f)); // stays where it is on the bone
	CHECK(Position(crate).x > 4.4f);
	CHECK(Position(cargo).x == doctest::Approx(3.0f).epsilon(0.05));
	CHECK(Position(cargo).y == doctest::Approx(cargoHeight).epsilon(0.02));
}
