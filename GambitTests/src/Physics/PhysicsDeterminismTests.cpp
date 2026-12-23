#include "Physics/PhysicsTestSupport.h"

#include "Gambit/Core/Timer.h"

#include <array>
#include <thread>

using namespace Gambit;
using namespace Gambit::Tests;

// Determinism and World::Copy (D-101) over a scene with everything at once: piles that collide and sleep, every joint,
// a motor, a breaking joint, a character that walks into things, a sensor, forces and impulses, and bodies that come
// and go.

namespace
{
	Entity AddBob(PhysicsScene& scene, const glm::vec3& position)
	{
		return scene.Box("Bob", position, { 0.25f, 0.25f, 0.25f });
	}

	void BuildPlayground(PhysicsScene& scene)
	{
		scene.Floor();
		for (int layer = 0; layer < 5; ++layer)
		{
			for (int i = 0; i < 5 - layer; ++i)
			{
				const float x = static_cast<float>(i) * 1.05f + static_cast<float>(layer) * 0.52f;
				scene.Box("Brick", { x, 0.55f + static_cast<float>(layer) * 1.02f, 0.0f }, { 0.5f, 0.5f, 0.5f });
			}
		}
		for (int i = 0; i < 12; ++i)
		{
			Entity ball = scene.Sphere(
				"Ball", { static_cast<float>(i % 3) * 0.3f, 8.0f + static_cast<float>(i) * 0.9f, 2.0f }, 0.35f);
			ball.GetComponent<RigidBodyComponent>().Restitution = 0.3f;
		}
		// At rest from the start: they fall asleep early.
		scene.Box("Sleeper", { -10.0f, 0.5f, 0.0f }, { 0.5f, 0.5f, 0.5f });
		scene.Box("Sleeper", { -10.0f, 1.5f, 0.0f }, { 0.5f, 0.5f, 0.5f });

		Entity hinge = AddBob(scene, { -4.0f, 6.0f, -3.0f });
		auto& swing = hinge.AddComponent<HingeJointComponent>();
		swing.Anchor = { -1.0f, 0.0f, 0.0f };
		swing.Axis = { 0.0f, 0.0f, 1.0f };
		Entity motor = AddBob(scene, { -6.0f, 4.0f, -3.0f });
		auto& spin = motor.AddComponent<HingeJointComponent>();
		spin.MotorEnabled = true;
		spin.MotorSpeedDeg = 200.0f;
		spin.MaxMotorTorque = 100.0f;
		Entity rope = AddBob(scene, { 1.0f, 9.0f, -3.0f });
		auto& line = rope.AddComponent<DistanceJointComponent>();
		line.ConnectedAnchor = { 0.0f, 10.0f, -3.0f };
		line.MinDistance = 0.0f;
		line.MaxDistance = 4.0f;
		Entity first = AddBob(scene, { 4.0f, 5.0f, -3.0f });
		Entity second = AddBob(scene, { 5.0f, 5.0f, -3.0f });
		second.AddComponent<FixedJointComponent>().ConnectedEntity = first.GetUUID();
		Entity weak = AddBob(scene, { 8.0f, 5.0f, -3.0f });
		weak.AddComponent<FixedJointComponent>().BreakForce = 40.0f;

		Entity zone = scene.Box("Zone", { 2.0f, 1.0f, 0.0f }, { 2.0f, 1.0f, 1.0f }, BodyType::Static);
		zone.GetComponent<RigidBodyComponent>().IsSensor = true;
		Entity platform = scene.Box("Platform", { 0.0f, 0.1f, 6.0f }, { 1.0f, 0.1f, 1.0f }, BodyType::Kinematic);
		platform.GetComponent<RigidBodyComponent>().LinearVelocity = { 0.3f, 0.0f, 0.0f };

		Entity hero = scene.Add("Hero", { -3.0f, 0.95f, 0.0f });
		hero.AddComponent<CharacterControllerComponent>().DesiredVelocity = { 1.5f, 0.0f, 0.0f };
	}

	// What gameplay does at certain ticks, the same in every world of a comparison.
	void Script(World& world, int tick)
	{
		PhysicsWorld& physics = *PhysicsWorld::Find(world);
		const auto spawn = [&world](std::string_view name, const glm::vec3& position) {
			Entity entity = world.CreateEntity(name);
			entity.AddComponent<TransformComponent>().Translation = position;
			entity.AddComponent<SphereColliderComponent>().Radius = 0.4f;
			entity.AddComponent<RigidBodyComponent>();
		};
		// Ids derived from the world's random generator, so that two worlds create the same entities.
		if (tick % 90 == 30)
		{
			spawn("Spawned", { 1.0f, 7.0f, 0.1f });
			spawn("Spawned", { 1.3f, 8.0f, 0.0f });
		}
		if (tick % 90 == 75)
		{
			if (const Entity gone = world.FindEntityByName("Spawned"))
			{
				world.DestroyEntity(gone);
			}
			if (const Entity gone = world.FindEntityByName("Brick"))
			{
				world.DestroyEntity(gone);
			}
		}
		if (tick % 70 == 50)
		{
			const Entity ball = world.FindEntityByName("Ball");
			physics.GetCommands().AddImpulse(ball.GetUUID(), { -20.0f, 15.0f, 1.0f });
			const Entity sleeper = world.FindEntityByName("Sleeper");
			physics.GetCommands().AddForce(sleeper.GetUUID(), { 900.0f, 0.0f, 0.0f });
		}
		if (tick == 200)
		{
			world.FindEntityByName("Hero").GetComponent<CharacterControllerComponent>().DesiredVelocity = { 0.0f, 0.0f,
				                                                                                            1.5f };
		}
	}

	struct Trace
	{
		std::vector<uint64_t> Hashes;
		int Enters = 0;
		int Exits = 0;
		int Triggers = 0;
		int Broken = 0;
	};

	Trace Run(World& world, int from, int to)
	{
		Trace trace;
		for (int tick = from; tick < to; ++tick)
		{
			Script(world, tick);
			world.Tick(TimeStep(PhysicsDelta));
			trace.Hashes.push_back(world.ComputeStateHash());
			trace.Enters += static_cast<int>(world.Events<CollisionEnterEvent>().ViewCurrent().size());
			trace.Exits += static_cast<int>(world.Events<CollisionExitEvent>().ViewCurrent().size());
			trace.Triggers += static_cast<int>(world.Events<TriggerEnterEvent>().ViewCurrent().size());
			trace.Broken += static_cast<int>(world.Events<JointBrokenEvent>().ViewCurrent().size());
		}
		return trace;
	}

	Scope<PhysicsScene> Playground(int32_t workers, TypeRegistry& types = PhysicsTestTypes())
	{
		PhysicsSetup setup;
		setup.WorkerThreads = workers;
		auto scene = CreateScope<PhysicsScene>(setup, types);
		scene->Scene->GetRandom().Seed(77);
		BuildPlayground(*scene);
		return scene;
	}

	// The first tick at which two traces differ, or -1.
	int FirstDifference(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b)
	{
		REQUIRE(a.size() == b.size());
		for (size_t i = 0; i < a.size(); ++i)
		{
			if (a[i] != b[i])
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	}
}

TEST_CASE(
	"Physics: the same simulation gives the same state every tick, whatever the number of threads"
	* doctest::test_suite("slow"))
{
	constexpr int Ticks = 600;
	const auto one = Playground(1);
	const Trace reference = Run(*one->Scene, 0, Ticks);
	// The scene does what the test is about.
	CHECK(reference.Enters > 30);
	CHECK(reference.Exits > 5);
	CHECK(reference.Triggers > 0);
	CHECK(reference.Broken == 1);
	CHECK(one->Physics().GetProblems().empty());

	for (const int32_t workers : { 1, 3, 0 })
	{
		CAPTURE(workers);
		const auto other = Playground(workers);
		const Trace trace = Run(*other->Scene, 0, Ticks);
		CHECK(FirstDifference(reference.Hashes, trace.Hashes) == -1);
	}
}

TEST_CASE("Physics: a copied world goes on exactly like the original" * doctest::test_suite("slow"))
{
	// Before anything moved, in the middle of the collapse, and when much sleeps.
	for (const int copyAt : { 0, 1, 40, 101, 420 })
	{
		CAPTURE(copyAt);
		const auto original = Playground(3);
		static_cast<void>(Run(*original->Scene, 0, copyAt));
		const Scope<World> copy = World::Copy(*original->Scene);
		PhysicsScene::Attach(*copy);
		REQUIRE(PhysicsWorld::Find(*copy) != nullptr);
		CHECK(PhysicsWorld::Find(*copy) != &original->Physics());
		if (copyAt > 0)
		{
			CHECK(PhysicsWorld::Find(*copy)->GetBodyCount() == original->Physics().GetBodyCount());
			CHECK(PhysicsWorld::Find(*copy)->GetJointCount() == original->Physics().GetJointCount());
		}
		if (copyAt == 40)
		{
			// Sleeping bodies are part of what is copied.
			const UUID sleeper = copy->FindEntityByName("Sleeper").GetUUID();
			CHECK_FALSE(original->Physics().IsAwake(sleeper));
			CHECK_FALSE(PhysicsWorld::Find(*copy)->IsAwake(sleeper));
		}
		CHECK(copy->ComputeStateHash() == original->Scene->ComputeStateHash());

		const Trace first = Run(*original->Scene, copyAt, copyAt + 240);
		const Trace second = Run(*copy, copyAt, copyAt + 240);
		CHECK(FirstDifference(first.Hashes, second.Hashes) == -1);
		CHECK(first.Enters == second.Enters);
		CHECK(first.Exits == second.Exits);

		// And a copy of the copy.
		const Scope<World> again = World::Copy(*copy);
		PhysicsScene::Attach(*again);
		CHECK(
			FirstDifference(
				Run(*copy, copyAt + 240, copyAt + 300).Hashes, Run(*again, copyAt + 240, copyAt + 300).Hashes)
			== -1);
	}
}

TEST_CASE("Physics: worlds that run at the same time do not notice each other" * doctest::test_suite("slow"))
{
	// Jolt has state of the whole process (its factory and types), which comes with the first world and goes with the
	// last: here the first and last come and go on every thread at once.
	constexpr int Ticks = 60;
	const std::vector<uint64_t> reference = [] {
		const auto scene = Playground(0);
		return Run(*scene->Scene, 0, Ticks).Hashes;
	}();
	std::array<std::vector<uint64_t>, 4> hashes;
	std::vector<std::thread> threads;
	threads.reserve(hashes.size());
	for (size_t index = 0; index < hashes.size(); ++index)
	{
		threads.emplace_back([&hashes, index] {
			TypeRegistry types; // belongs to one thread
			RegisterEngineTypes(types);
			for (int round = 0; round < 2; ++round)
			{
				const auto scene = Playground(index % 2 == 0 ? 0 : 1, types);
				hashes[index] = Run(*scene->Scene, 0, Ticks).Hashes;
			}
		});
	}
	for (std::thread& thread : threads)
	{
		thread.join();
	}
	for (const std::vector<uint64_t>& result : hashes)
	{
		CHECK(FirstDifference(reference, result) == -1);
	}
}

TEST_CASE("Physics: worlds can go in any order, copies before and after their originals")
{
	PhysicsSetup setup;
	setup.WorkerThreads = 1;
	std::vector<Scope<World>> worlds;
	for (int index = 0; index < 6; ++index)
	{
		if (index % 2 == 1)
		{
			worlds.push_back(World::Copy(*worlds.back()));
			PhysicsScene::Attach(*worlds.back(), setup);
			continue;
		}
		PhysicsScene scene(setup);
		scene.Floor();
		scene.Sphere("Ball", { 0.0f, 2.0f, 0.0f }, 0.5f).AddComponent<FixedJointComponent>();
		scene.Add("Hero", { 5.0f, 1.0f, 0.0f }).AddComponent<CharacterControllerComponent>();
		scene.Tick(5);
		worlds.push_back(std::move(scene.Scene));
	}
	for (const size_t gone : { 0u, 4u, 2u, 0u, 1u })
	{
		worlds.erase(worlds.begin() + static_cast<std::ptrdiff_t>(gone));
		for (const Scope<World>& world : worlds)
		{
			world->Tick(TimeStep(PhysicsDelta));
			CHECK(PhysicsWorld::Find(*world)->GetBodyCount() == 2);
			CHECK(PhysicsWorld::Find(*world)->GetJointCount() == 1);
		}
	}
	CHECK(worlds.size() == 1);
}

TEST_CASE("Physics: a copy made before the first tick sees later edits like the original")
{
	World world(PhysicsTestTypes());
	Entity lift = world.CreateEntity("Lift");
	lift.AddComponent<TransformComponent>();
	lift.AddComponent<BoxColliderComponent>();
	lift.AddComponent<RigidBodyComponent>().Type = BodyType::Kinematic;
	PhysicsScene::Attach(world);
	// Moved after its body was made: a move with a velocity, in the copy as well.
	lift.GetComponent<TransformComponent>().Translation.x = 1.0f;
	const Scope<World> copy = World::Copy(world);
	PhysicsScene::Attach(*copy);
	for (World* ticked : { &world, copy.get() })
	{
		ticked->Tick(TimeStep(PhysicsDelta));
	}
	CHECK(lift.GetComponent<RigidBodyComponent>().LinearVelocity.x == doctest::Approx(60.0f));
	CHECK(copy->ComputeStateHash() == world.ComputeStateHash());
}

TEST_CASE("Physics: what was near a body a step ago does not count, in a world as little as in its copy")
{
	PhysicsSetup setup;
	setup.Settings.Gravity = glm::vec3(0.0f);
	PhysicsScene scene(setup);
	scene.Sphere("Sleeper", { 50.0f, 0.0f, 0.0f }, 0.5f);
	Entity drifter = scene.Sphere("Drifter", { 0.0f, 0.0f, 0.0f }, 0.5f);
	drifter.GetComponent<RigidBodyComponent>().LinearDamping = 0.0f;
	scene.Tick(40);
	REQUIRE_FALSE(scene.Physics().IsAwake(drifter.GetUUID()));

	// So slow that it falls asleep again. Removing something wakes what is within 0.1 m of it, and the gap to the post
	// passes that in the last of these ticks: the trees of the broad phase still hold the way of the whole tick.
	drifter.GetComponent<RigidBodyComponent>().LinearVelocity.x = 0.02f;
	const float way = 0.02f * PhysicsDelta;
	const Entity post = scene.Box("Post", { -1.1f + 14.5f * way, 0.0f, 0.0f }, glm::vec3(0.5f), BodyType::Static);
	scene.Tick(15);
	REQUIRE(Position(drifter).x == doctest::Approx(15.0f * way));

	const Scope<World> copy = World::Copy(*scene.Scene);
	PhysicsScene::Attach(*copy);
	copy->DestroyEntity(copy->TryGetEntity(post.GetUUID()));
	scene.Scene->DestroyEntity(post);
	int awake = 0;
	for (int tick = 0; tick < 60; ++tick)
	{
		scene.Tick();
		copy->Tick(TimeStep(PhysicsDelta));
		const bool isAwake = scene.Physics().IsAwake(drifter.GetUUID());
		REQUIRE(PhysicsWorld::Find(*copy)->IsAwake(drifter.GetUUID()) == isAwake);
		awake += isAwake ? 1 : 0;
	}
	CHECK(awake < 20); // it was half asleep, and nothing woke it
}

TEST_CASE("Physics: a thousand boxes (scale)" * doctest::test_suite("slow"))
{
	PhysicsScene scene;
	scene.Floor(100.0f);
	for (int i = 0; i < 1000; ++i)
	{
		// 100 columns of 10, close enough to topple into each other.
		const glm::vec3 position(
			static_cast<float>(i % 10) * 1.1f, 0.6f + static_cast<float>(i / 100) * 1.1f,
			static_cast<float>(i / 10 % 10) * 1.1f);
		scene.Box("Box", position, { 0.5f, 0.5f, 0.5f });
	}
	constexpr int Ticks = 180;
	const Timer timer;
	scene.Tick(Ticks);
	MESSAGE("1000 boxes: " << timer.ElapsedMilliseconds() / Ticks << " ms per tick");
	CHECK(scene.Physics().GetBodyCount() == 1001);
	CHECK(scene.Physics().GetProblems().empty());
}
