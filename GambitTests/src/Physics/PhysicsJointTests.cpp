#include "Physics/PhysicsTestSupport.h"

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
