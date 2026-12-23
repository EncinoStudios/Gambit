#include "Physics/PhysicsTestSupport.h"

#include <cmath>
#include <limits>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr float Gravity = 9.81f;

	// A character 1.8 m tall standing on the floor at the origin (its origin is the middle of the capsule).
	Entity Hero(PhysicsScene& scene, const glm::vec3& feet = glm::vec3(0.0f))
	{
		Entity hero = scene.Add("Hero", feet + glm::vec3(0.0f, 0.9f, 0.0f));
		hero.AddComponent<CharacterControllerComponent>();
		return hero;
	}

	// Walks at `speed` along +X for `ticks`.
	void Walk(PhysicsScene& scene, Entity hero, int ticks, float speed = 2.0f)
	{
		hero.GetComponent<CharacterControllerComponent>().DesiredVelocity = { speed, 0.0f, 0.0f };
		scene.Tick(ticks);
	}

	// A ramp rising along +X from (1, 0).
	Entity Ramp(PhysicsScene& scene, float degrees)
	{
		const float radians = degrees * 3.14159265f / 180.0f;
		const glm::vec3 along(std::cos(radians), std::sin(radians), 0.0f);
		const glm::vec3 up(-along.y, along.x, 0.0f);
		// Half length 6, half thickness 0.5: the top surface starts at (1, 0).
		Entity ramp = scene.Box(
			"Ramp", glm::vec3(1.0f, 0.0f, 0.0f) + along * 6.0f - up * 0.5f, { 6.0f, 0.5f, 3.0f }, BodyType::Static);
		ramp.GetComponent<TransformComponent>().Rotation = glm::angleAxis(radians, glm::vec3(0.0f, 0.0f, 1.0f));
		return ramp;
	}
}

TEST_CASE("Physics: a character falls, lands and walks on the ground")
{
	PhysicsScene scene;
	Entity floor = scene.Floor();
	Entity hero = Hero(scene, { 0.0f, 2.0f, 0.0f });
	auto& character = hero.GetComponent<CharacterControllerComponent>();
	scene.Tick(10);
	CHECK_FALSE(character.IsGrounded);
	// Semi-implicit integration, like a body.
	const float fallen = Gravity * PhysicsDelta * PhysicsDelta * 10 * 11 / 2.0f;
	CHECK(Position(hero).y == doctest::Approx(2.9f - fallen).epsilon(0.001));
	CHECK(character.Velocity.y == doctest::Approx(-Gravity * 10 * PhysicsDelta).epsilon(0.001));

	scene.Tick(60);
	CHECK(character.IsGrounded);
	CHECK(character.GroundEntity == floor.GetUUID());
	CHECK(character.GroundNormal.y == doctest::Approx(1.0f));
	CHECK(Position(hero).y == doctest::Approx(0.9f).epsilon(0.03));
	CHECK(character.Velocity.y == doctest::Approx(0.0f));

	const float start = Position(hero).x;
	Walk(scene, hero, 60);
	CHECK(Position(hero).x - start == doctest::Approx(2.0f).epsilon(0.02));
	CHECK(character.Velocity.x == doctest::Approx(2.0f).epsilon(0.02));
	CHECK(character.IsGrounded);
	Walk(scene, hero, 1, 0.0f);
	CHECK(character.Velocity.x == doctest::Approx(0.0f));
}

TEST_CASE("Physics: a character jumps with an upward velocity and lands again")
{
	PhysicsScene scene;
	scene.Floor();
	Entity hero = Hero(scene);
	auto& character = hero.GetComponent<CharacterControllerComponent>();
	scene.Tick(30);
	REQUIRE(character.IsGrounded);

	character.DesiredVelocity.y = 5.0f;
	scene.Tick();
	character.DesiredVelocity.y = 0.0f;
	CHECK_FALSE(character.IsGrounded);
	float highest = 0.0f;
	for (int i = 0; i < 90; ++i)
	{
		scene.Tick();
		highest = std::max(highest, Position(hero).y - 0.9f);
	}
	CHECK(highest == doctest::Approx(5.0f * 5.0f / (2.0f * Gravity)).epsilon(0.06));
	CHECK(character.IsGrounded);
}

TEST_CASE("Physics: a character climbs steps up to its step height")
{
	PhysicsScene scene;
	scene.Floor();
	Entity hero = Hero(scene);
	auto& character = hero.GetComponent<CharacterControllerComponent>();
	// Three stairs of 0.25 m, then a wall of 0.6 m.
	for (int i = 0; i < 3; ++i)
	{
		const float height = 0.25f * static_cast<float>(i + 1);
		const float x = 2.0f + static_cast<float>(i);
		scene.Box("Stair", { x, height / 2.0f, 0.0f }, { 0.5f, height / 2.0f, 2.0f }, BodyType::Static);
	}
	scene.Box("Block", { 5.0f, 0.675f, 0.0f }, { 0.5f, 0.675f, 2.0f }, BodyType::Static);
	scene.Tick(10);

	Walk(scene, hero, 115); // 3.8 m: onto the third stair
	CHECK(character.IsGrounded);
	CHECK(Position(hero).y == doctest::Approx(0.75f + 0.9f).epsilon(0.03));
	Walk(scene, hero, 100);
	// The block is 0.6 m above the stair: it stops there.
	CHECK(Position(hero).x == doctest::Approx(4.5f - 0.3f).epsilon(0.03));
	CHECK(Position(hero).y == doctest::Approx(1.65f).epsilon(0.03));
	CHECK(character.Velocity.x == doctest::Approx(0.0f).epsilon(0.05));

	SUBCASE("a lower step height stops at the first stair")
	{
		Entity short_ = scene.Add("Short", { 0.0f, 0.9f, 1.0f });
		auto& other = short_.AddComponent<CharacterControllerComponent>();
		other.StepHeight = 0.1f;
		Walk(scene, short_, 120);
		CHECK(Position(short_).x < 1.3f);
		CHECK(Position(short_).y == doctest::Approx(0.9f).epsilon(0.05));
	}
}

TEST_CASE("Physics: a character walks up slopes and not up steep ones")
{
	const auto climbed = [](float degrees) {
		PhysicsScene scene;
		scene.Floor();
		Ramp(scene, degrees);
		Entity hero = Hero(scene);
		scene.Tick(10);
		Walk(scene, hero, 180);
		return Position(hero);
	};
	const glm::vec3 gentle = climbed(30.0f);
	CHECK(gentle.x > 4.0f);
	CHECK(gentle.y - 0.9f > 1.5f);
	const glm::vec3 steep = climbed(60.0f);
	CHECK(steep.x < 1.5f);
	CHECK(steep.y - 0.9f < 0.3f);
}

TEST_CASE("Physics: bodies, sensors and rays notice a character")
{
	PhysicsScene scene;
	scene.Floor();
	Entity zone = scene.Box("Zone", { 4.0f, 1.0f, 0.0f }, { 0.5f, 1.0f, 1.0f }, BodyType::Static);
	zone.GetComponent<RigidBodyComponent>().IsSensor = true;
	Entity crate = scene.Box("Crate", { 2.0f, 0.4f, 0.0f }, { 0.4f, 0.4f, 0.4f });
	crate.GetComponent<RigidBodyComponent>().Mass = 5.0f;
	Entity hero = Hero(scene);
	scene.Tick(10);

	const std::optional<RayHit> hit = scene.Physics().Raycast({ 0.0f, 5.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, 10.0f);
	REQUIRE(hit);
	CHECK(hit->Entity == hero.GetUUID());
	CHECK(hit->Point.y == doctest::Approx(1.8f).epsilon(0.03));
	CHECK(scene.Physics().GetCharacterCount() == 1);

	int entered = 0;
	hero.GetComponent<CharacterControllerComponent>().DesiredVelocity = { 2.0f, 0.0f, 0.0f };
	for (int i = 0; i < 180; ++i)
	{
		scene.Tick();
		for (const TriggerEnterEvent& event : scene.Events<TriggerEnterEvent>())
		{
			entered += event.EntityA == zone.GetUUID() && event.EntityB == hero.GetUUID() ? 1 : 0;
		}
	}
	CHECK(entered == 1);
	CHECK(Position(crate).x > 3.0f); // pushed along

	scene.Scene->DestroyEntity(hero);
	scene.Tick();
	CHECK(scene.Physics().GetCharacterCount() == 0);
}

TEST_CASE("Physics: characters can be teleported, ride platforms and do not pass each other")
{
	PhysicsScene scene;
	scene.Floor();
	Entity hero = Hero(scene);
	auto& character = hero.GetComponent<CharacterControllerComponent>();

	SUBCASE("teleport")
	{
		scene.Tick(10);
		hero.GetComponent<TransformComponent>().Translation = { 7.0f, 0.9f, 3.0f };
		scene.Tick();
		CHECK(Position(hero).x == doctest::Approx(7.0f));
		CHECK(Position(hero).z == doctest::Approx(3.0f));
	}
	SUBCASE("its capsule stands upright however the entity is turned")
	{
		hero.GetComponent<TransformComponent>().Rotation = glm::angleAxis(1.2f, glm::normalize(glm::vec3(1, 1, 0)));
		scene.Tick(30);
		CHECK(Position(hero).y == doctest::Approx(0.9f).epsilon(0.03));
		CHECK(character.IsGrounded);
	}
	SUBCASE("a moving platform carries it")
	{
		Entity platform = scene.Box("Platform", { 0.0f, 3.0f, 0.0f }, { 2.0f, 0.25f, 2.0f }, BodyType::Kinematic);
		hero.GetComponent<TransformComponent>().Translation = { 0.0f, 4.15f, 0.0f };
		scene.Tick(30);
		REQUIRE(character.GroundEntity == platform.GetUUID());
		platform.GetComponent<RigidBodyComponent>().LinearVelocity = { 1.0f, 0.0f, 0.0f };
		scene.Tick(120);
		CHECK(Position(hero).x == doctest::Approx(Position(platform).x).epsilon(0.1));
		CHECK(Position(hero).x > 1.8f);
		CHECK(character.IsGrounded);
	}
	SUBCASE("another character stops it")
	{
		Entity other = Hero(scene, { 3.0f, 0.0f, 0.0f });
		scene.Tick(10);
		Walk(scene, hero, 180);
		CHECK(glm::distance(Position(hero), Position(other)) > 0.55f);
	}
	SUBCASE("hostile values do no harm")
	{
		character.DesiredVelocity = glm::vec3(std::numeric_limits<float>::quiet_NaN());
		character.Height = -1.0f;
		character.Radius = 1.0e20f;
		character.MaxSlopeDeg = std::numeric_limits<float>::infinity();
		scene.Tick(5);
		CHECK(std::isfinite(Position(hero).y));
		CHECK_FALSE(scene.Physics().GetProblems().empty());
	}
}

TEST_CASE("Physics: a character keeps to the ground down stairs and slopes and falls off ledges from rest")
{
	PhysicsScene scene;
	scene.Floor();
	SUBCASE("stairs")
	{
		// Four stairs of 0.25 m down from a landing at 1 m; the last is the floor.
		scene.Box("Landing", { -2.0f, 0.5f, 0.0f }, { 2.0f, 0.5f, 2.0f }, BodyType::Static);
		for (int i = 0; i < 3; ++i)
		{
			const float height = 0.75f - 0.25f * static_cast<float>(i);
			scene.Box(
				"Stair", { 0.2f + 0.4f * static_cast<float>(i), height / 2.0f, 0.0f }, { 0.2f, height / 2.0f, 2.0f },
				BodyType::Static);
		}
	}
	SUBCASE("slope")
	{
		Entity slope = scene.Box("Slope", glm::vec3(0.0f), { 3.0f, 0.5f, 3.0f }, BodyType::Static);
		const float angle = -glm::radians(25.0f);
		slope.GetComponent<TransformComponent>().Rotation = glm::angleAxis(angle, glm::vec3(0.0f, 0.0f, 1.0f));
		// Its top passes (-1, 1).
		const glm::vec3 up(-std::sin(angle), std::cos(angle), 0.0f);
		slope.GetComponent<TransformComponent>().Translation =
			glm::vec3(-1.0f, 1.0f, 0.0f) + glm::vec3(std::cos(angle), std::sin(angle), 0.0f) * 1.0f - up * 0.5f;
	}
	Entity hero = Hero(scene, { -1.0f, 1.05f, 0.0f });
	auto& character = hero.GetComponent<CharacterControllerComponent>();
	scene.Tick(20);
	REQUIRE(character.IsGrounded);
	const float speed = 4.0f;
	character.DesiredVelocity = { speed, 0.0f, 0.0f };
	int airborne = 0;
	for (int i = 0; i < 45; ++i) // 3 m
	{
		scene.Tick();
		airborne += character.IsGrounded ? 0 : 1;
	}
	CHECK(airborne == 0);
	CHECK(Position(hero).x > 1.6f);
	CHECK(Position(hero).y == doctest::Approx(0.9f).epsilon(0.05));
}

TEST_CASE("Physics: a character that walks off a ledge starts to fall from rest")
{
	PhysicsScene scene;
	scene.Box("Ledge", { -2.0f, -0.5f, 0.0f }, { 2.0f, 0.5f, 2.0f }, BodyType::Static);
	Entity hero = Hero(scene, { -1.0f, 0.0f, 0.0f });
	auto& character = hero.GetComponent<CharacterControllerComponent>();
	Walk(scene, hero, 20, 0.0f);
	character.DesiredVelocity = { 3.0f, 0.0f, 0.0f };
	int ticks = 0;
	while (character.IsGrounded && ++ticks < 100)
	{
		scene.Tick();
	}
	CHECK(Position(hero).x > 0.0f);
	CHECK(Position(hero).x < 0.35f);
	CHECK(character.Velocity.y > -0.7f);
	const float before = character.Velocity.y;
	scene.Tick(30);
	CHECK(character.Velocity.y - before == doctest::Approx(-Gravity * 0.5f).epsilon(0.01));
	CHECK(character.Velocity.x == doctest::Approx(3.0f).epsilon(0.01));
}

TEST_CASE("Physics: ceilings, walls and steep ground stop a character without catching it")
{
	PhysicsScene scene;
	scene.Floor();
	Entity hero = Hero(scene);
	auto& character = hero.GetComponent<CharacterControllerComponent>();
	SUBCASE("a jump ends at the ceiling")
	{
		scene.Box("Ceiling", { 0.0f, 2.6f, 0.0f }, { 3.0f, 0.5f, 3.0f }, BodyType::Static);
		scene.Tick(5);
		character.DesiredVelocity.y = 6.0f;
		scene.Tick();
		character.DesiredVelocity.y = 0.0f;
		float highest = 0.0f;
		int ticks = 1;
		while (!character.IsGrounded && ++ticks < 200)
		{
			scene.Tick();
			highest = std::max(highest, Position(hero).y + 0.9f);
		}
		CHECK(highest <= 2.1f);
		CHECK(highest > 2.05f);
		// Up 0.3 m in three ticks and down again in a quarter of a second: it did not hang there.
		CHECK(ticks < 25);
	}
	SUBCASE("it slides along a wall")
	{
		scene.Box("Wall", { 1.0f, 1.0f, 0.0f }, { 0.5f, 1.0f, 20.0f }, BodyType::Static);
		scene.Tick(5);
		character.DesiredVelocity = { 2.0f, 0.0f, 2.0f };
		scene.Tick(60);
		CHECK(Position(hero).x == doctest::Approx(0.2f).epsilon(0.15));
		CHECK(Position(hero).z == doctest::Approx(2.0f).epsilon(0.05));
		CHECK(character.Velocity.x == doctest::Approx(0.0f).epsilon(0.05));
		CHECK(character.Velocity.z == doctest::Approx(2.0f).epsilon(0.05));
		CHECK(character.IsGrounded);
	}
	SUBCASE("it steps over a low wall and stops at one that is higher than its step")
	{
		scene.Box("Low", { 1.5f, 0.125f, 0.0f }, { 0.05f, 0.125f, 3.0f }, BodyType::Static);
		scene.Box("High", { 4.0f, 0.25f, 0.0f }, { 0.05f, 0.25f, 3.0f }, BodyType::Static);
		scene.Tick(5);
		Walk(scene, hero, 180, 3.0f);
		CHECK(Position(hero).x == doctest::Approx(3.65f).epsilon(0.02));
		CHECK(Position(hero).y == doctest::Approx(0.9f).epsilon(0.05));
	}
	SUBCASE("it slides down what is too steep to stand on")
	{
		Ramp(scene, 60.0f);
		hero.GetComponent<TransformComponent>().Translation = { 3.0f, 5.2f, 0.0f };
		scene.Tick(20);
		CHECK_FALSE(character.IsGrounded);
		int ticks = 20;
		while (!character.IsGrounded && ++ticks < 300)
		{
			scene.Tick();
		}
		// Like anything without friction: about 3.8 m down in little more than a second.
		CHECK(ticks < 90);
		CHECK(ticks > 50);
		CHECK(Position(hero).y == doctest::Approx(0.9f).epsilon(0.03));
	}
}

TEST_CASE("Physics: platforms carry a character up, down and around")
{
	PhysicsScene scene;
	Entity platform = scene.Box("Platform", { 0.0f, -0.25f, 0.0f }, { 3.0f, 0.25f, 3.0f }, BodyType::Kinematic);
	auto& motion = platform.GetComponent<RigidBodyComponent>();
	Entity hero = Hero(scene, { 2.0f, 0.0f, 0.0f });
	auto& character = hero.GetComponent<CharacterControllerComponent>();
	scene.Tick(20);
	REQUIRE(character.IsGrounded);
	int airborne = 0;
	const auto ride = [&](int ticks) {
		for (int i = 0; i < ticks; ++i)
		{
			scene.Tick();
			airborne += character.IsGrounded ? 0 : 1;
		}
	};
	SUBCASE("up and down")
	{
		// A lift that starts and stops gently; one that stops at once throws what is on it, as it should.
		for (int i = 0; i < 240; ++i)
		{
			motion.LinearVelocity.y = 2.0f * std::sin(static_cast<float>(i) * 3.14159265f / 120.0f);
			ride(1);
			REQUIRE(Position(hero).y - Position(platform).y == doctest::Approx(1.15f).epsilon(0.05));
		}
		CHECK(airborne == 0);
	}
	SUBCASE("around")
	{
		motion.AngularVelocity = { 0.0f, 1.0f, 0.0f };
		ride(188); // half a turn
		CHECK(airborne == 0);
		CHECK(Position(hero).x == doctest::Approx(-2.0f).epsilon(0.03));
		CHECK(std::abs(Position(hero).z) < 0.1f);
	}
	SUBCASE("written transforms, as an animation does")
	{
		for (int i = 0; i < 90; ++i)
		{
			platform.GetComponent<TransformComponent>().Translation += glm::vec3(0.02f, 0.01f, 0.0f);
			ride(1);
		}
		CHECK(airborne == 0);
		CHECK(Position(hero).x == doctest::Approx(2.0f + 90 * 0.02f).epsilon(0.03));
	}
	SUBCASE("and a jump leaves them behind unless gameplay adds their velocity")
	{
		motion.LinearVelocity = { 2.0f, 0.0f, 0.0f };
		ride(30);
		const float start = Position(hero).x;
		character.DesiredVelocity = { 0.0f, 4.0f, 0.0f };
		scene.Tick();
		CHECK(character.Velocity.y == doctest::Approx(4.0f - Gravity * PhysicsDelta).epsilon(0.01));
		SUBCASE("without")
		{
			character.DesiredVelocity = glm::vec3(0.0f);
			scene.Tick(30);
			CHECK(Position(hero).x - start < 0.1f);
		}
		SUBCASE("with")
		{
			character.DesiredVelocity = { 2.0f, 0.0f, 0.0f };
			scene.Tick(30);
			CHECK(Position(hero).x - start == doctest::Approx(31.0f * 2.0f * PhysicsDelta).epsilon(0.02));
		}
	}
}

TEST_CASE("Physics: characters push and are pushed")
{
	PhysicsScene scene;
	scene.Floor();
	Entity hero = Hero(scene);
	auto& character = hero.GetComponent<CharacterControllerComponent>();
	SUBCASE("a moving wall takes it along, against another it is not thrown out of the world")
	{
		Entity wall = scene.Box("Mover", { -1.0f, 1.0f, 0.0f }, { 0.5f, 1.0f, 2.0f }, BodyType::Kinematic);
		scene.Box("Stop", { 3.0f, 1.0f, 0.0f }, { 0.5f, 1.0f, 2.0f }, BodyType::Static);
		scene.Tick(5);
		wall.GetComponent<RigidBodyComponent>().LinearVelocity = { 1.0f, 0.0f, 0.0f };
		scene.Tick(90);
		CHECK(Position(hero).x == doctest::Approx(Position(wall).x + 0.8f).epsilon(0.05));
		scene.Tick(120); // crushed
		CHECK(glm::length(Position(hero)) < 10.0f);
	}
	SUBCASE("a heavy crate resists its strength, a light one does not")
	{
		Entity light = scene.Box("Light", { 1.5f, 0.4f, 0.0f }, glm::vec3(0.4f));
		light.GetComponent<RigidBodyComponent>().Mass = 5.0f;
		Entity strong = Hero(scene, { 0.0f, 0.0f, 5.0f });
		Entity heavy = scene.Box("Heavy", { 1.5f, 0.4f, 5.0f }, glm::vec3(0.4f));
		heavy.GetComponent<RigidBodyComponent>().Mass = 500.0f;
		scene.Tick(5);
		strong.GetComponent<CharacterControllerComponent>().DesiredVelocity = { 2.0f, 0.0f, 0.0f };
		Walk(scene, hero, 120);
		CHECK(Position(light).x > 3.0f);
		CHECK(Position(heavy).x < 1.6f);
		CHECK(Position(strong).x < 0.9f);
	}
	SUBCASE("two that walk into each other stop, and one can stand on the other")
	{
		Entity other = Hero(scene, { 2.0f, 0.0f, 0.0f });
		Entity rider = Hero(scene, { 2.0f, 1.9f, 0.0f });
		scene.Tick(20);
		CHECK(rider.GetComponent<CharacterControllerComponent>().IsGrounded);
		CHECK(rider.GetComponent<CharacterControllerComponent>().GroundEntity == other.GetUUID());
		scene.Scene->DestroyEntity(rider);
		other.GetComponent<CharacterControllerComponent>().DesiredVelocity = { -2.0f, 0.0f, 0.0f };
		Walk(scene, hero, 120);
		CHECK(Position(other).x - Position(hero).x > 0.55f);
		CHECK(Position(other).x - Position(hero).x < 0.75f);
		CHECK(std::abs(Position(hero).z) < 0.3f);
		CHECK(character.IsGrounded);
	}
}

TEST_CASE("Physics: a character that crouches stays in the sensors that it is in")
{
	PhysicsScene scene;
	scene.Floor();
	Entity zone = scene.Box("Zone", { 0.0f, 1.0f, 0.0f }, { 2.0f, 1.0f, 2.0f }, BodyType::Static);
	zone.GetComponent<RigidBodyComponent>().IsSensor = true;
	Entity hero = Hero(scene);
	auto& character = hero.GetComponent<CharacterControllerComponent>();
	scene.Tick(10);
	size_t events = 0;
	const auto tick = [&](int count) {
		for (int i = 0; i < count; ++i)
		{
			scene.Tick();
			events += scene.Events<TriggerEnterEvent>().size() + scene.Events<TriggerExitEvent>().size();
		}
	};
	character.Height = 1.0f;
	hero.GetComponent<TransformComponent>().Translation.y -= 0.4f; // the feet stay where they are
	tick(1);
	CHECK(character.IsGrounded);
	tick(10);
	CHECK(Position(hero).y == doctest::Approx(0.5f).epsilon(0.05));
	character.Height = 1.8f;
	hero.GetComponent<TransformComponent>().Translation.y += 0.4f;
	character.DesiredVelocity.y = 5.0f; // standing up and jumping in one tick
	tick(1);
	character.DesiredVelocity.y = 0.0f;
	CHECK(character.Velocity.y > 4.0f);
	CHECK(events == 0);
}

TEST_CASE("Physics: a character's own gravity makes wall runs, climbing and launches in the air")
{
	PhysicsScene scene;
	scene.Floor();
	scene.Box("Wall", { 1.0f, 3.0f, 0.0f }, { 0.5f, 3.0f, 20.0f }, BodyType::Static);
	Entity hero = Hero(scene, { 0.1f, 1.0f, 0.0f });
	auto& character = hero.GetComponent<CharacterControllerComponent>();
	SUBCASE("less of it: along the wall, hardly falling")
	{
		character.GravityFactor = 0.1f;
		character.DesiredVelocity = { 1.0f, 0.0f, 5.0f };
		scene.Tick(60);
		CHECK(Position(hero).z == doctest::Approx(5.0f).epsilon(0.05));
		CHECK(Position(hero).x == doctest::Approx(0.2f).epsilon(0.15));
		CHECK(Position(hero).y == doctest::Approx(1.9f - 0.1f * Gravity * 0.5f).epsilon(0.03));
	}
	SUBCASE("none of it: where it is told to, up a wall and off its top")
	{
		character.GravityFactor = 0.0f;
		character.DesiredVelocity = glm::vec3(0.0f);
		scene.Tick(30);
		CHECK(Position(hero).y == doctest::Approx(1.9f));
		character.DesiredVelocity = { 0.5f, 3.0f, 0.0f };
		scene.Tick(120);
		CHECK(Position(hero).y == doctest::Approx(7.9f).epsilon(0.01));
		character.DesiredVelocity = { 2.0f, 0.0f, 0.0f };
		scene.Tick(120); // over the wall and past its edge, without being pulled down to it
		CHECK(Position(hero).x > 3.0f);
		CHECK(Position(hero).y == doctest::Approx(7.9f).epsilon(0.01));
		character.GravityFactor = 1.0f;
		character.DesiredVelocity = glm::vec3(0.0f);
		scene.Tick(120);
		CHECK(character.IsGrounded);
	}
	SUBCASE("none of it, over a low ledge: it flies on instead of stepping down")
	{
		scene.Box("Ledge", { -5.0f, 0.1f, 0.0f }, { 1.0f, 0.1f, 1.0f }, BodyType::Static);
		hero.GetComponent<TransformComponent>().Translation = { -5.0f, 1.1f, 0.0f };
		scene.Tick(30);
		REQUIRE(character.IsGrounded);
		const float height = Position(hero).y;
		character.GravityFactor = 0.0f;
		character.DesiredVelocity = { -2.0f, 0.0f, 0.0f };
		scene.Tick(90);
		CHECK(Position(hero).x < -7.5f);
		CHECK(Position(hero).y == doctest::Approx(height).epsilon(0.001));
	}
	SUBCASE("a second jump in the air")
	{
		scene.Tick(5);
		REQUIRE_FALSE(character.IsGrounded);
		character.Velocity.y = 5.0f;
		scene.Tick();
		CHECK(character.Velocity.y == doctest::Approx(5.0f - Gravity * PhysicsDelta));
	}
}
