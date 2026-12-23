#include "Physics/PhysicsTestSupport.h"

#include "TestSupport.h"

#include <array>
#include <cmath>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr float Gravity = 9.81f;

	Entity Bob(PhysicsScene& scene, const glm::vec3& position, float mass = 2.0f)
	{
		Entity box = scene.Box("Bob", position, { 0.25f, 0.25f, 0.25f });
		auto& body = box.GetComponent<RigidBodyComponent>();
		body.Mass = mass;
		body.LinearDamping = 0.0f;
		body.AngularDamping = 0.0f;
		return box;
	}
}

TEST_CASE("Physics: a fixed joint holds a body where it was and breaks under more than its limit")
{
	PhysicsScene scene;
	Entity bob = Bob(scene, { 1.0f, 5.0f, 0.0f });
	auto& joint = bob.AddComponent<FixedJointComponent>();
	joint.BreakForce = 30.0f; // holds the weight of 2 kg (19.6 N)
	scene.Tick(120);
	CHECK(scene.Physics().GetJointCount() == 1);
	CHECK(Position(bob).y == doctest::Approx(5.0f).epsilon(0.001));
	CHECK(Position(bob).x == doctest::Approx(1.0f).epsilon(0.001));

	bob.GetComponent<RigidBodyComponent>().Mass = 4.0f; // 39 N
	std::vector<JointBrokenEvent> broken;
	for (int i = 0; i < 30; ++i)
	{
		scene.Tick();
		const auto events = scene.Events<JointBrokenEvent>();
		broken.insert(broken.end(), events.begin(), events.end());
	}
	REQUIRE(broken.size() == 1);
	CHECK(broken[0].Entity == bob.GetUUID());
	CHECK(broken[0].ConnectedEntity == UUID());
	CHECK(broken[0].Force == doctest::Approx(4.0f * Gravity).epsilon(0.05));
	CHECK(joint.IsBroken);
	CHECK(scene.Physics().GetJointCount() == 0);
	CHECK(Position(bob).y < 4.5f);

	SUBCASE("mending it takes the pose it has then")
	{
		joint.IsBroken = false;
		joint.BreakForce = 0.0f;
		bob.GetComponent<RigidBodyComponent>().LinearVelocity = glm::vec3(0.0f);
		scene.Tick();
		const float height = Position(bob).y;
		scene.Tick(60);
		CHECK(Position(bob).y == doctest::Approx(height).epsilon(0.01));
	}
}

TEST_CASE("Physics: a fixed joint breaks under torque")
{
	PhysicsScene scene;
	Entity bob = Bob(scene, { 2.0f, 5.0f, 0.0f });
	auto& joint = bob.AddComponent<FixedJointComponent>();
	joint.Anchor = { -2.0f, 0.0f, 0.0f }; // a 2 m arm: 39 Nm
	joint.BreakTorque = 100.0f;
	scene.Tick(60);
	CHECK_FALSE(joint.IsBroken);
	joint.BreakTorque = 20.0f;
	scene.Tick(5);
	CHECK(joint.IsBroken);
}

TEST_CASE("Physics: a fixed joint between two bodies moves them as one")
{
	PhysicsScene scene;
	scene.Floor();
	Entity left = Bob(scene, { 0.0f, 3.0f, 0.0f });
	Entity right = Bob(scene, { 3.0f, 3.0f, 0.0f });
	right.AddComponent<FixedJointComponent>().ConnectedEntity = left.GetUUID();
	scene.Tick(180);
	CHECK(glm::distance(Position(left), Position(right)) == doctest::Approx(3.0f).epsilon(0.01));

	// Destroying one end ends the joint, and the other is free.
	right.GetComponent<TransformComponent>().Translation.y += 3.0f;
	left.GetComponent<TransformComponent>().Translation.y += 3.0f;
	scene.Scene->DestroyEntity(left);
	scene.Tick(120);
	CHECK(scene.Physics().GetJointCount() == 0);
	CHECK(Position(right).y == doctest::Approx(0.25f).epsilon(0.05));
}

TEST_CASE("Physics: a hinge swings about its axis, within its limits")
{
	PhysicsScene scene;
	// A pendulum: hinged at the origin about Z, released level.
	Entity bob = Bob(scene, { 1.0f, 0.0f, 0.0f });
	auto& joint = bob.AddComponent<HingeJointComponent>();
	joint.Anchor = { -1.0f, 0.0f, 0.0f };
	joint.Axis = { 0.0f, 0.0f, 1.0f };

	SUBCASE("free, it keeps its distance to the pivot")
	{
		float lowest = 0.0f;
		for (int i = 0; i < 90; ++i)
		{
			scene.Tick();
			CHECK(glm::length(Position(bob)) == doctest::Approx(1.0f).epsilon(0.02));
			CHECK(std::abs(Position(bob).z) < 1.0e-3f);
			lowest = std::min(lowest, Position(bob).y);
		}
		CHECK(lowest < -0.97f);
	}
	SUBCASE("limits stop it")
	{
		joint.LimitsEnabled = true;
		joint.MinAngleDeg = -30.0f;
		joint.MaxAngleDeg = 30.0f;
		scene.Tick(120);
		// 30 degrees below level, whichever way the angle counts.
		CHECK(Position(bob).y == doctest::Approx(-0.5f).epsilon(0.05));
		CHECK(Position(bob).x == doctest::Approx(std::sqrt(0.75f)).epsilon(0.05));
	}
}

TEST_CASE("Physics: a hinge motor turns at its speed with limited torque")
{
	PhysicsSetup setup;
	setup.Settings.Gravity = glm::vec3(0.0f);
	PhysicsScene scene(setup);
	Entity wheel = Bob(scene, { 0.0f, 0.0f, 0.0f });
	auto& joint = wheel.AddComponent<HingeJointComponent>();
	joint.MotorEnabled = true;
	joint.MotorSpeedDeg = 90.0f;
	joint.MaxMotorTorque = 1000.0f;
	scene.Tick(30);
	CHECK(std::abs(wheel.GetComponent<RigidBodyComponent>().AngularVelocity.y) == doctest::Approx(1.5708f));
	joint.MotorSpeedDeg = -180.0f;
	scene.Tick(30);
	CHECK(std::abs(wheel.GetComponent<RigidBodyComponent>().AngularVelocity.y) == doctest::Approx(3.14159f));

	// Without torque it does not turn what resists.
	joint.MaxMotorTorque = 0.0f;
	wheel.GetComponent<RigidBodyComponent>().AngularDamping = 10.0f;
	scene.Tick(120);
	CHECK(glm::length(wheel.GetComponent<RigidBodyComponent>().AngularVelocity) < 0.01f);
}

TEST_CASE("Physics: a distance joint is a rope or a rod")
{
	PhysicsScene scene;
	Entity anchor = scene.Box("Anchor", { 0.0f, 10.0f, 0.0f }, { 0.25f, 0.25f, 0.25f }, BodyType::Static);
	Entity bob = Bob(scene, { 0.0f, 9.0f, 0.0f });
	auto& joint = bob.AddComponent<DistanceJointComponent>();
	joint.ConnectedEntity = anchor.GetUUID();

	SUBCASE("the distance it was made with")
	{
		scene.Tick(90);
		CHECK(Position(bob).y == doctest::Approx(9.0f).epsilon(0.001));
	}
	SUBCASE("a rope lets it fall until it is taut")
	{
		joint.MinDistance = 0.0f;
		joint.MaxDistance = 3.0f;
		scene.Tick(180);
		CHECK(Position(bob).y == doctest::Approx(7.0f).epsilon(0.005));
	}
	SUBCASE("changing the distance moves it, too much force breaks it")
	{
		scene.Tick(10);
		joint.MinDistance = 2.0f;
		joint.MaxDistance = 2.0f;
		scene.Tick(120);
		CHECK(Position(bob).y == doctest::Approx(8.0f).epsilon(0.01));
		joint.BreakForce = 10.0f;
		scene.Tick(5);
		CHECK(joint.IsBroken);
		scene.Tick(30);
		CHECK(Position(bob).y < 7.0f);
	}
}

namespace
{
	// A door of 1 x 1.8 x 0.1 m, hinged at its edge to the face of a static post that it touches.
	struct Door
	{
		Entity Post;
		Entity Leaf;

		Door(PhysicsScene& scene, bool collideConnected)
		{
			Post = scene.Box("Post", { 0.0f, 1.0f, 0.0f }, { 0.1f, 1.0f, 0.1f }, BodyType::Static);
			Leaf = scene.Box("Leaf", { 0.6f, 1.0f, 0.0f }, { 0.5f, 0.9f, 0.05f });
			Leaf.GetComponent<RigidBodyComponent>().GravityFactor = 0.0f;
			auto& hinge = Leaf.AddComponent<HingeJointComponent>();
			hinge.ConnectedEntity = Post.GetUUID();
			hinge.Anchor = { -0.5f, 0.0f, 0.0f };
			hinge.CollideConnected = collideConnected;
		}

		// How far a push opens it, in degrees.
		[[nodiscard]] float Push(PhysicsScene& scene)
		{
			for (int tick = 0; tick < 60; ++tick)
			{
				scene.Physics().GetCommands().AddForce(Leaf.GetUUID(), { 0.0f, 0.0f, 400.0f });
				scene.Tick();
			}
			const glm::quat& turned = Leaf.GetComponent<TransformComponent>().Rotation;
			return glm::degrees(2.0f * std::asin(std::min(std::abs(turned.y), 1.0f)));
		}
	};

	// Two overlapping bodies without gravity that push each other apart as soon as they may collide.
	struct OverlappingPair
	{
		PhysicsScene Scene;
		Entity First;
		Entity Second;

		OverlappingPair()
			: Scene(Weightless())
		{
			First = Bob(Scene, { 0.0f, 0.0f, 0.0f });
			Second = Bob(Scene, { 0.3f, 0.0f, 0.0f });
		}

		[[nodiscard]] static PhysicsSetup Weightless()
		{
			PhysicsSetup setup;
			setup.Settings.Gravity = glm::vec3(0.0f);
			return setup;
		}

		// Whether the two touch in the next ticks.
		[[nodiscard]] static bool Touch(World& world, int ticks = 3)
		{
			bool touched = false;
			for (int tick = 0; tick < ticks; ++tick)
			{
				world.Tick(TimeStep(PhysicsDelta));
				touched = touched || !world.Events<CollisionEnterEvent>().ViewCurrent().empty();
			}
			return touched;
		}
	};
}

TEST_CASE("Physics: a door hinged to its frame opens, unless the two are told to collide")
{
	PhysicsScene free;
	CHECK(Door(free, false).Push(free) > 70.0f);
	PhysicsScene jammed;
	CHECK(Door(jammed, true).Push(jammed) < 15.0f);
}

TEST_CASE("Physics: jointed bodies collide again when the last joint between them lets go")
{
	OverlappingPair pair;
	World& world = *pair.Scene.Scene;
	pair.Second.AddComponent<FixedJointComponent>().ConnectedEntity = pair.First.GetUUID();
	// A second joint of the same pair, the other way round.
	auto& rope = pair.First.AddComponent<DistanceJointComponent>();
	rope.ConnectedEntity = pair.Second.GetUUID();
	rope.MaxDistance = 5.0f;
	CHECK_FALSE(OverlappingPair::Touch(world));
	CHECK(pair.Scene.Physics().GetJointCount() == 2);

	// One of the two goes: the other still holds them.
	SUBCASE("removed")
	{
		pair.Second.RemoveComponent<FixedJointComponent>();
		CHECK_FALSE(OverlappingPair::Touch(world));
		pair.First.RemoveComponent<DistanceJointComponent>();
		CHECK(OverlappingPair::Touch(world));
	}
	SUBCASE("broken by gameplay")
	{
		pair.Second.GetComponent<FixedJointComponent>().IsBroken = true;
		CHECK_FALSE(OverlappingPair::Touch(world));
		rope.IsBroken = true;
		CHECK(OverlappingPair::Touch(world));
		// Mended, they let go of each other again, with an Exit.
		rope.IsBroken = false;
		pair.Scene.Tick();
		CHECK(pair.Scene.Events<CollisionExitEvent>().size() == 1);
	}
	SUBCASE("broken by force")
	{
		pair.Second.RemoveComponent<FixedJointComponent>();
		rope.MinDistance = 0.0f;
		rope.MaxDistance = 0.3f;
		rope.BreakForce = 5.0f;
		pair.Scene.Tick();
		pair.Scene.Physics().GetCommands().AddImpulse(pair.Second.GetUUID(), { 0.4f, 0.0f, 0.0f });
		bool broken = false;
		for (int tick = 0; tick < 10 && !broken; ++tick)
		{
			CHECK(pair.Scene.Events<CollisionEnterEvent>().empty());
			pair.Scene.Tick();
			broken = !pair.Scene.Events<JointBrokenEvent>().empty();
		}
		REQUIRE(broken);
		CHECK(OverlappingPair::Touch(world));
	}
	SUBCASE("switched to colliding, one joint after the other")
	{
		pair.Second.GetComponent<FixedJointComponent>().CollideConnected = true;
		CHECK_FALSE(OverlappingPair::Touch(world));
		rope.CollideConnected = true;
		CHECK(OverlappingPair::Touch(world));
		CHECK(pair.Scene.Physics().GetJointCount() == 2);
	}
	SUBCASE("in a copied world, for itself alone")
	{
		const Scope<World> copy = World::Copy(world);
		PhysicsScene::Attach(*copy);
		CHECK_FALSE(OverlappingPair::Touch(*copy));
		copy->TryGetEntity(pair.Second.GetUUID()).RemoveComponent<FixedJointComponent>();
		CHECK_FALSE(OverlappingPair::Touch(*copy));
		copy->TryGetEntity(pair.First.GetUUID()).RemoveComponent<DistanceJointComponent>();
		CHECK(OverlappingPair::Touch(*copy));
		CHECK_FALSE(OverlappingPair::Touch(world));
	}
	SUBCASE("one of the bodies is replaced: its index says nothing about the next one")
	{
		world.DestroyEntity(pair.First);
		pair.Scene.Tick();
		Entity next = Bob(pair.Scene, Position(pair.Second) + glm::vec3(0.2f, 0.0f, 0.0f));
		CHECK(OverlappingPair::Touch(world));
		CHECK(next.HasComponent<RigidBodyComponent>());
		CHECK(world.GetProblems().empty()); // play may destroy the other end of a joint
	}
}

TEST_CASE("Physics: a joint waits for a disabled entity and reports one that never had a body")
{
	const ScopedLogCapture capture;
	PhysicsScene scene;
	Entity hook = scene.Box("Hook", { 0.0f, 5.0f, 0.0f }, { 0.1f, 0.1f, 0.1f }, BodyType::Static);
	hook.AddComponent<DisabledComponent>();
	Entity lamp = Bob(scene, { 0.0f, 4.0f, 0.0f });
	lamp.AddComponent<FixedJointComponent>().ConnectedEntity = hook.GetUUID();
	scene.Tick(5);
	CHECK(scene.Physics().GetJointCount() == 0);
	CHECK(scene.Scene->GetProblems().empty());
	hook.RemoveComponent<DisabledComponent>();
	scene.Tick();
	CHECK(scene.Physics().GetJointCount() == 1);

	lamp.GetComponent<FixedJointComponent>().ConnectedEntity = scene.Add("Bare", glm::vec3(0.0f)).GetUUID();
	scene.Tick(5);
	REQUIRE(scene.Scene->GetProblems().size() == 1);
	CHECK(scene.Scene->GetProblems()[0].find("'Bob'") != std::string::npos);
}

TEST_CASE("Physics: a body cast along its motion passes through what it is jointed to")
{
	// Continuous collision detection has a filter of its own in Jolt.
	const auto passes = [](bool collideConnected) {
		PhysicsSetup setup;
		setup.Settings.Gravity = glm::vec3(0.0f);
		PhysicsScene scene(setup);
		Entity wall = scene.Box("Wall", { 5.0f, 0.0f, 0.0f }, { 0.05f, 2.0f, 2.0f }, BodyType::Static);
		Entity bullet = scene.Sphere("Bullet", { 0.0f, 0.0f, 0.0f }, 0.1f);
		auto& body = bullet.GetComponent<RigidBodyComponent>();
		body.Quality = MotionQuality::LinearCast;
		body.LinearVelocity = { 300.0f, 0.0f, 0.0f };
		auto& rope = bullet.AddComponent<DistanceJointComponent>();
		rope.ConnectedEntity = wall.GetUUID();
		rope.MinDistance = 0.0f;
		rope.MaxDistance = 1000.0f;
		rope.CollideConnected = collideConnected;
		scene.Tick(5);
		return Position(bullet).x > 6.0f;
	};
	CHECK(passes(false));
	CHECK_FALSE(passes(true));
}

TEST_CASE("Physics: a character walks through what it is jointed to")
{
	const auto reached = [](bool jointed) {
		PhysicsScene scene;
		scene.Floor();
		Entity crate = scene.Box("Crate", { 1.5f, 0.5f, 0.0f }, { 0.5f, 0.5f, 0.5f });
		crate.GetComponent<RigidBodyComponent>().Mass = 5000.0f;
		Entity hero = scene.Add("Hero", { 0.0f, 0.95f, 0.0f });
		hero.AddComponent<CharacterControllerComponent>().DesiredVelocity = { 2.0f, 0.0f, 0.0f };
		if (jointed)
		{
			auto& rope = crate.AddComponent<DistanceJointComponent>();
			rope.ConnectedEntity = hero.GetUUID();
			rope.MinDistance = 0.0f;
			rope.MaxDistance = 50.0f;
		}
		scene.Tick(120);
		return Position(hero).x;
	};
	CHECK(reached(false) < 1.0f);
	CHECK(reached(true) > 3.0f);
}

TEST_CASE("Physics: child entities carry further joints of the same body")
{
	PhysicsScene scene;
	// One body glued to two others with two fixed joints: its own and a child's.
	Entity middle = Bob(scene, { 0.0f, 5.0f, 0.0f });
	Entity left = scene.Box("Left", { -1.0f, 5.0f, 0.0f }, { 0.25f, 0.25f, 0.25f }, BodyType::Static);
	Entity right = Bob(scene, { 1.0f, 5.0f, 0.0f });
	middle.AddComponent<FixedJointComponent>().ConnectedEntity = left.GetUUID();
	Entity glue = scene.Add("Glue", { 0.25f, 0.0f, 0.0f });
	REQUIRE(scene.Scene->SetParent(glue, middle));
	auto& joint = glue.AddComponent<FixedJointComponent>();
	joint.ConnectedEntity = right.GetUUID();
	scene.Tick(60);
	CHECK(scene.Physics().GetJointCount() == 2);
	CHECK(scene.Physics().GetProblems().empty());
	CHECK(Position(middle).y == doctest::Approx(5.0f).epsilon(0.01));
	CHECK(Position(right).y == doctest::Approx(5.0f).epsilon(0.01));

	SUBCASE("the event names the child")
	{
		joint.BreakForce = 1.0f;
		scene.Tick();
		const auto broken = scene.Events<JointBrokenEvent>();
		REQUIRE(broken.size() == 1);
		CHECK(broken[0].Entity == glue.GetUUID());
		CHECK(broken[0].ConnectedEntity == right.GetUUID());
		CHECK(scene.Physics().GetJointCount() == 1);
	}
	SUBCASE("a joint to a child of its own body is refused")
	{
		joint.ConnectedEntity = middle.GetUUID();
		const ScopedLogCapture capture;
		scene.Tick();
		CHECK(scene.Physics().GetJointCount() == 1);
		CHECK(capture.Contains(LogLevel::Error, "'Glue'"));
	}
	SUBCASE("destroying the body ends the child's joint")
	{
		scene.Scene->DestroyEntity(middle);
		scene.Tick(30);
		CHECK(scene.Physics().GetJointCount() == 0);
		CHECK(Position(right).y < 4.5f);
	}
	SUBCASE("a child that moves to another body takes its joint along")
	{
		Entity other = Bob(scene, { 1.0f, 6.0f, 0.0f });
		REQUIRE(scene.Scene->SetParent(glue, other));
		scene.Tick(30);
		CHECK(scene.Physics().GetJointCount() == 2);
		CHECK(glm::distance(Position(other), Position(right)) == doctest::Approx(1.0f).epsilon(0.02));
		CHECK(Position(right).y < 4.9f); // the two fall, held by nothing
	}
}

TEST_CASE("Physics: a blow breaks a joint in whichever collision step it lands")
{
	for (const uint32_t steps : { 1u, 2u, 4u })
	{
		CAPTURE(steps);
		PhysicsSetup setup;
		setup.Settings.CollisionSteps = steps;
		PhysicsScene scene(setup);
		Entity fixed = Bob(scene, { 0.0f, 5.0f, 0.0f });
		fixed.AddComponent<FixedJointComponent>().BreakForce = 1000.0f;
		Entity hinged = Bob(scene, { 5.0f, 5.0f, 0.0f });
		hinged.AddComponent<HingeJointComponent>().BreakForce = 1000.0f;
		scene.Tick(10);
		REQUIRE(scene.Physics().GetJointCount() == 2);
		// The solver works against an impulse in the first step only.
		const glm::vec3 blow(0.0f, 0.0f, 50.0f);
		CHECK(scene.Physics().GetCommands().AddImpulse(fixed.GetUUID(), blow));
		CHECK(scene.Physics().GetCommands().AddImpulse(hinged.GetUUID(), blow));
		scene.Tick();
		CHECK(fixed.GetComponent<FixedJointComponent>().IsBroken);
		CHECK(hinged.GetComponent<HingeJointComponent>().IsBroken);
		const auto broken = scene.Events<JointBrokenEvent>();
		REQUIRE(broken.size() == 2);
		CHECK(broken[0].Force > 1000.0f);

		// What holds the weight in one step holds it in several.
		Entity resting = Bob(scene, { 10.0f, 5.0f, 0.0f });
		resting.AddComponent<FixedJointComponent>().BreakForce = 30.0f;
		scene.Tick(60);
		CHECK_FALSE(resting.GetComponent<FixedJointComponent>().IsBroken);
	}
}

TEST_CASE("Physics: hundreds of glued chunks are made and break in one tick")
{
	PhysicsScene scene;
	scene.Floor();
	constexpr int Side = 6;
	std::vector<UUID> chunks;
	for (int index = 0; index < Side * Side * Side; ++index)
	{
		const glm::vec3 cell(index % Side, index / Side % Side, index / Side / Side);
		Entity chunk = scene.Box("Chunk", cell * 0.5f + glm::vec3(0.0f, 0.25f, 0.0f), glm::vec3(0.25f));
		const std::array<int, 3> steps = { 1, Side, Side * Side };
		for (int axis = 0; axis < 3; ++axis)
		{
			if (cell[axis] > 0.0f)
			{
				Entity glue = scene.Add("Glue", glm::vec3(0.0f));
				REQUIRE(scene.Scene->SetParent(glue, chunk));
				auto& joint = glue.AddComponent<FixedJointComponent>();
				joint.ConnectedEntity = chunks[static_cast<size_t>(index - steps[static_cast<size_t>(axis)])];
				joint.BreakForce = 1.0e6f;
			}
		}
		chunks.push_back(chunk.GetUUID());
	}
	scene.Tick();
	CHECK(scene.Physics().GetJointCount() == 3 * Side * Side * (Side - 1));
	CHECK(scene.Physics().GetProblems().empty());
	CHECK(scene.Events<JointBrokenEvent>().empty());

	for (const auto [handle, joint] : scene.Scene->View<FixedJointComponent>().each())
	{
		joint.BreakForce = 1.0e-3f;
	}
	scene.Tick();
	CHECK(scene.Physics().GetJointCount() < 100);
	const auto broken = scene.Events<JointBrokenEvent>();
	CHECK(std::ranges::is_sorted(broken, {}, &JointBrokenEvent::Entity));
}
