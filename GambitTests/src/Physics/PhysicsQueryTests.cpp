#include "Physics/PhysicsTestSupport.h"

#include "Gambit/Physics/PhysicsSettings.h"
#include "Gambit/Renderer/DebugDraw.h"

#include <cmath>
#include <limits>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	const glm::vec3 Down(0.0f, -1.0f, 0.0f);
	const glm::vec3 Right(1.0f, 0.0f, 0.0f);
}

TEST_CASE("Physics: a ray reports entity, point, normal, distance and fraction")
{
	PhysicsScene scene;
	Entity ball = scene.Sphere("Ball", { 10.0f, 0.0f, 0.0f }, 2.0f, BodyType::Static);
	scene.Tick();

	// The direction need not be normalized.
	const std::optional<RayHit> hit = scene.Physics().Raycast({ 0.0f, 0.0f, 0.0f }, { 5.0f, 0.0f, 0.0f }, 20.0f);
	REQUIRE(hit);
	CHECK(hit->Entity == ball.GetUUID());
	CHECK(hit->Distance == doctest::Approx(8.0f));
	CHECK(hit->Fraction == doctest::Approx(0.4f));
	CHECK(hit->Point.x == doctest::Approx(8.0f));
	CHECK(hit->Normal.x == doctest::Approx(-1.0f));
	CHECK_FALSE(scene.Physics().Raycast({ 0.0f, 0.0f, 0.0f }, Right, 7.9f));
	CHECK_FALSE(scene.Physics().Raycast({ 0.0f, 0.0f, 0.0f }, -Right, 20.0f));

	// From inside, the normal points back along the ray.
	const std::optional<RayHit> inside = scene.Physics().Raycast({ 10.0f, 0.0f, 0.0f }, Right, 1.0f);
	REQUIRE(inside);
	CHECK(inside->Distance == 0.0f);
	CHECK(inside->Normal == -Right);
}

TEST_CASE("Physics: all hits are sorted by distance, every one of a body's shapes, sensors and ignored bodies left out")
{
	PhysicsScene scene;
	// Created far to near: the order of creation is not the order of the hits.
	std::vector<Entity> boxes;
	for (const float x : { 30.0f, 10.0f, 20.0f })
	{
		boxes.push_back(scene.Box("Box", { x, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }, BodyType::Static));
	}
	// Two shapes, one body: asking for all hits gives both (D-103).
	Entity pair = scene.Add("Pair", { 0.0f, 0.0f, 0.0f });
	pair.AddComponent<RigidBodyComponent>().Type = BodyType::Static;
	for (const float x : { 45.0f, 40.0f })
	{
		Entity part = scene.Add("Part", { x, 0.0f, 0.0f });
		part.AddComponent<SphereColliderComponent>().Radius = 1.0f;
		REQUIRE(scene.Scene->SetParent(part, pair));
	}
	Entity sensor = scene.Box("Sensor", { 5.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }, BodyType::Static);
	sensor.GetComponent<RigidBodyComponent>().IsSensor = true;
	scene.Tick();

	const std::vector<RayHit> hits = scene.Physics().RaycastAll(glm::vec3(0.0f), Right, 100.0f);
	REQUIRE(hits.size() == 5);
	CHECK(hits[0].Entity == boxes[1].GetUUID());
	CHECK(hits[1].Entity == boxes[2].GetUUID());
	CHECK(hits[2].Entity == boxes[0].GetUUID());
	CHECK(hits[3].Entity == pair.GetUUID());
	CHECK(hits[0].Distance == doctest::Approx(9.0f));
	CHECK(hits[3].Distance == doctest::Approx(39.0f));
	CHECK(hits[4].Entity == pair.GetUUID());
	CHECK(hits[4].Distance == doctest::Approx(44.0f));

	QueryFilter filter;
	filter.IncludeSensors = true;
	CHECK(scene.Physics().Raycast(glm::vec3(0.0f), Right, 100.0f, filter)->Entity == sensor.GetUUID());
	filter.IncludeSensors = false;
	filter.Ignore = boxes[1].GetUUID();
	CHECK(scene.Physics().Raycast(glm::vec3(0.0f), Right, 100.0f, filter)->Entity == boxes[2].GetUUID());

	// Equal distances are told apart by UUID.
	Entity above = scene.Box("Above", { 60.0f, 1.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }, BodyType::Static);
	Entity below = scene.Box("Below", { 60.0f, -1.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }, BodyType::Static);
	scene.Tick();
	const std::vector<RayHit> tied = scene.Physics().RaycastAll({ 50.0f, 0.0f, 0.0f }, Right, 10.0f);
	REQUIRE(tied.size() == 2);
	CHECK(tied[0].Entity == std::min(above.GetUUID(), below.GetUUID()));
	CHECK(tied[1].Entity == std::max(above.GetUUID(), below.GetUUID()));
}

TEST_CASE("Physics: shape casts stop where the swept volume touches")
{
	PhysicsScene scene;
	Entity wall = scene.Box("Wall", { 10.0f, 0.0f, 0.0f }, { 1.0f, 5.0f, 5.0f }, BodyType::Static);
	scene.Tick();
	QueryShape shape;
	shape.Radius = 0.5f;
	const glm::vec3 origin(0.0f);

	const std::optional<RayHit> sphere = scene.Physics().ShapeCast(shape, origin, Right, 20.0f);
	REQUIRE(sphere);
	CHECK(sphere->Entity == wall.GetUUID());
	CHECK(sphere->Distance == doctest::Approx(8.5f).epsilon(0.001)); // wall face at 9, radius 0.5
	CHECK(sphere->Point.x == doctest::Approx(9.0f).epsilon(0.001));
	CHECK(sphere->Normal.x == doctest::Approx(-1.0f));

	shape.Kind = QueryShape::Type::Box;
	shape.HalfExtents = { 2.0f, 0.5f, 0.5f };
	CHECK(scene.Physics().ShapeCast(shape, origin, Right, 20.0f)->Distance == doctest::Approx(7.0f).epsilon(0.001));
	// Turned a quarter about Z it is 0.5 wide along X.
	shape.Rotation = glm::quat(0.7071068f, 0.0f, 0.0f, 0.7071068f);
	CHECK(scene.Physics().ShapeCast(shape, origin, Right, 20.0f)->Distance == doctest::Approx(8.5f).epsilon(0.001));

	shape = QueryShape();
	shape.Kind = QueryShape::Type::Capsule;
	shape.Radius = 0.25f;
	shape.HalfHeight = 1.0f;
	CHECK(scene.Physics().ShapeCast(shape, origin, Right, 20.0f)->Distance == doctest::Approx(8.75f).epsilon(0.001));
	CHECK_FALSE(scene.Physics().ShapeCast(shape, origin, Right, 8.0f));
}

TEST_CASE("Physics: overlaps list the bodies in the volume by UUID")
{
	PhysicsScene scene;
	std::vector<UUID> near;
	for (int i = 0; i < 6; ++i)
	{
		near.push_back(
			scene.Sphere("Near", { static_cast<float>(i) * 0.1f, 0.0f, 0.0f }, 0.5f, BodyType::Static).GetUUID());
	}
	scene.Sphere("Far", { 10.0f, 0.0f, 0.0f }, 0.5f, BodyType::Static);
	scene.Tick();
	std::ranges::sort(near);

	QueryShape shape;
	shape.Radius = 1.0f;
	CHECK(scene.Physics().Overlap(shape, glm::vec3(0.0f)) == near);
	CHECK(scene.Physics().Overlap(shape, { 5.0f, 0.0f, 0.0f }).empty());
	shape.Kind = QueryShape::Type::Box;
	shape.HalfExtents = { 20.0f, 1.0f, 1.0f };
	CHECK(scene.Physics().Overlap(shape, glm::vec3(0.0f)).size() == 7);
}

TEST_CASE("Physics: hostile query arguments find nothing")
{
	PhysicsScene scene;
	scene.Floor();
	scene.Tick();
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float infinity = std::numeric_limits<float>::infinity();
	const glm::vec3 above(0.0f, 5.0f, 0.0f);
	const PhysicsWorld& physics = scene.Physics();
	CHECK(physics.Raycast(above, Down, 10.0f));
	CHECK_FALSE(physics.Raycast({ nan, 5.0f, 0.0f }, Down, 10.0f));
	CHECK_FALSE(physics.Raycast(above, glm::vec3(0.0f), 10.0f));
	CHECK_FALSE(physics.Raycast(above, { 0.0f, -infinity, 0.0f }, 10.0f));
	CHECK_FALSE(physics.Raycast(above, Down, -1.0f));
	CHECK_FALSE(physics.Raycast(above, Down, nan));
	CHECK_FALSE(physics.Raycast(above, Down, infinity));
	QueryShape shape;
	shape.Radius = -1.0f;
	CHECK_FALSE(physics.ShapeCast(shape, above, Down, 10.0f));
	CHECK(physics.Overlap(shape, glm::vec3(0.0f)).empty());
	shape.Radius = 1.0e30f;
	CHECK(physics.Overlap(shape, glm::vec3(0.0f)).empty());
	shape.Radius = 0.5f;
	shape.Rotation = glm::quat(0.0f, 0.0f, 0.0f, 0.0f);
	CHECK(physics.Overlap(shape, glm::vec3(0.0f)).empty());
}

TEST_CASE("Physics: the bodies of a world answer queries as soon as physics is attached")
{
	// The bodies of an authored level are there before its first system runs (D-103).
	World world(PhysicsTestTypes());
	Entity floor = world.CreateEntity("Floor");
	floor.AddComponent<TransformComponent>().Translation = { 0.0f, -0.5f, 0.0f };
	floor.AddComponent<BoxColliderComponent>().HalfExtents = { 5.0f, 0.5f, 5.0f };
	PhysicsScene::Attach(world);
	const std::optional<RayHit> hit = PhysicsWorld::Find(world)->Raycast({ 0.0f, 5.0f, 0.0f }, Down, 10.0f);
	REQUIRE(hit);
	CHECK(hit->Entity == floor.GetUUID());
	CHECK(hit->Distance == doctest::Approx(5.0f));
}

TEST_CASE("Physics: the outlines of colliders lie on what is collided")
{
	PhysicsScene scene;
	scene.Box("Box", { 3.0f, 0.0f, 0.0f }, { 1.0f, 2.0f, 3.0f }, BodyType::Static);
	scene.Tick();
	DebugDrawList list;
	scene.Physics().DrawColliders(list);
	REQUIRE(list.GetLineCount() > 0);
	glm::vec3 lowest(1.0e9f);
	glm::vec3 highest(-1.0e9f);
	for (const DebugLine& line : list.GetLines())
	{
		for (const glm::vec3& point : { line.Start, line.End })
		{
			lowest = glm::min(lowest, point);
			highest = glm::max(highest, point);
		}
	}
	CHECK(glm::distance(lowest, glm::vec3(2.0f, -2.0f, -3.0f)) < 0.01f);
	CHECK(glm::distance(highest, glm::vec3(4.0f, 2.0f, 3.0f)) < 0.01f);
}
