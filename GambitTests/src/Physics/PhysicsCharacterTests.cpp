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
