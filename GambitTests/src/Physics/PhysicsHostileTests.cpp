#include "Physics/PhysicsTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Core/MemoryMount.h"
#include "Gambit/Core/VFS.h"
#include "Gambit/ECS/Components/CoreComponents.h"
#include "Gambit/Math/Random.h"
#include "Gambit/Physics/PhysicsWorld.h"
#include "Gambit/Reflection/ComponentInfo.h"
#include "Gambit/Renderer/MeshSource.h"

#include <doctest/doctest.h>

#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

// Every number of every physics component (and of Transform), one after the other, is set to values that no author
// means: from the start and in the middle of the simulation. The fields come from reflection, so a new one is covered
// as soon as it is registered.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr float NaN = std::numeric_limits<float>::quiet_NaN();
	constexpr float Infinity = std::numeric_limits<float>::infinity();
	constexpr float HostileValues[] = { NaN,      Infinity, -Infinity, 0.0f,    -0.0f,   -1.0f,   1.0e-42f,
		                                1.0e-12f, 1.0e4f,   1.0e6f,    1.0e19f, -1.0e6f, 3.0e38f, -3.0e38f };

	// How many numbers a value holds, and the value with one of them replaced.
	[[nodiscard]] size_t CountNumbers(const FieldValue& value)
	{
		return std::visit(
			[]<typename T>(const T& held) -> size_t {
				if constexpr (std::is_same_v<T, float>)
				{
					return 1;
				}
				else if constexpr (std::is_same_v<T, glm::vec3> || std::is_same_v<T, glm::quat>)
				{
					return static_cast<size_t>(T::length());
				}
				else if constexpr (std::is_same_v<T, std::vector<glm::vec3>>)
				{
					return held.size() * 3;
				}
				else
				{
					return 0;
				}
			},
			value);
	}

	[[nodiscard]] float* FindNumber(FieldValue& value, size_t index)
	{
		return std::visit(
			[index]<typename T>(T& held) -> float* {
				if constexpr (std::is_same_v<T, float>)
				{
					return &held;
				}
				else if constexpr (std::is_same_v<T, glm::vec3> || std::is_same_v<T, glm::quat>)
				{
					return &held[static_cast<glm::length_t>(index)];
				}
				else if constexpr (std::is_same_v<T, std::vector<glm::vec3>>)
				{
					return &held[index / 3][static_cast<glm::length_t>(index % 3)];
				}
				else
				{
					return nullptr;
				}
			},
			value);
	}

	// A small world with one entity whose fields are attacked.
	struct Victim
	{
		std::string Name;
		std::function<Entity(PhysicsScene&)> Make;
		std::vector<std::string> Components;
	};

	template<typename Collider>
	[[nodiscard]] Victim BodyWith(std::string name, BodyType type)
	{
		return { name,
			     [type](PhysicsScene& scene) {
					 Entity entity = scene.Add("Victim", { 0.0f, 1.0f, 0.0f });
					 auto& collider = entity.AddComponent<Collider>();
					 if constexpr (std::is_same_v<Collider, ConvexHullColliderComponent>)
					 {
						 collider.Points = { { 0.0f, 0.0f, 0.0f },
					                         { 1.0f, 0.0f, 0.0f },
					                         { 0.0f, 1.0f, 0.0f },
					                         { 0.0f, 0.0f, 1.0f },
					                         { 1.0f, 1.0f, 1.0f } };
					 }
					 entity.AddComponent<RigidBodyComponent>().Type = type;
					 return entity;
				 },
			     { name, "RigidBody", "Transform" } };
	}

	template<typename Joint>
	[[nodiscard]] Victim JointOf(std::string name)
	{
		return { name,
			     [](PhysicsScene& scene) {
					 Entity entity = scene.Box("Victim", { 0.0f, 3.0f, 0.0f }, glm::vec3(0.25f));
					 const Entity other = scene.Box("Other", { 1.0f, 3.0f, 0.0f }, glm::vec3(0.25f));
					 auto& joint = entity.AddComponent<Joint>();
					 joint.ConnectedEntity = other.GetUUID();
					 if constexpr (std::is_same_v<Joint, HingeJointComponent>)
					 {
						 joint.LimitsEnabled = true;
						 joint.MotorEnabled = true;
						 joint.MotorSpeedDeg = 90.0f;
					 }
					 return entity;
				 },
			     { name } };
	}

	[[nodiscard]] std::vector<Victim> MakeVictims()
	{
		std::vector<Victim> victims = {
			BodyWith<BoxColliderComponent>("BoxCollider", BodyType::Dynamic),
			BodyWith<BoxColliderComponent>("BoxCollider", BodyType::Kinematic),
			BodyWith<BoxColliderComponent>("BoxCollider", BodyType::Static),
			BodyWith<SphereColliderComponent>("SphereCollider", BodyType::Dynamic),
			BodyWith<CapsuleColliderComponent>("CapsuleCollider", BodyType::Dynamic),
			BodyWith<CylinderColliderComponent>("CylinderCollider", BodyType::Dynamic),
			BodyWith<ConvexHullColliderComponent>("ConvexHullCollider", BodyType::Dynamic),
			JointOf<FixedJointComponent>("FixedJoint"),
			JointOf<HingeJointComponent>("HingeJoint"),
			JointOf<DistanceJointComponent>("DistanceJoint"),
		};
		victims.push_back({ "CharacterController",
		                    [](PhysicsScene& scene) {
								Entity entity = scene.Add("Victim", { 0.0f, 0.9f, 0.0f });
								entity.AddComponent<CharacterControllerComponent>().DesiredVelocity = { 1.0f, 0.0f,
				                                                                                        0.0f };
								scene.Box("Pushed", { 1.0f, 0.5f, 0.0f }, glm::vec3(0.5f));
								return entity;
							},
		                    { "CharacterController", "Transform" } });
		// The parent's transform decides where the body below it is.
		victims.push_back({ "Parent",
		                    [](PhysicsScene& scene) {
								Entity parent = scene.Add("Victim", { 0.0f, 1.0f, 0.0f });
								Entity child = scene.Box("Child", { 0.0f, 1.0f, 0.0f }, glm::vec3(0.5f));
								REQUIRE(scene.Scene->SetParent(child, parent));
								return parent;
							},
		                    { "Transform" } });
		return victims;
	}

	// Points as bad exports have them: flat or thin along any axis, tiny or large, in clusters, on a grid, doubled.
	[[nodiscard]] std::vector<glm::vec3> MakePoints(Random& random)
	{
		glm::vec3 size;
		for (int axis = 0; axis < 3; ++axis)
		{
			size[axis] = std::pow(10.0f, random.RangeFloat(-4.5f, 2.5f));
		}
		const bool grid = random.NextBool(0.3f);
		std::vector<glm::vec3> points(4 + random.NextBounded(60));
		for (size_t index = 0; index < points.size(); ++index)
		{
			if (index > 0 && random.NextBool(0.2f))
			{
				const glm::vec3 twin = points[random.NextBounded(static_cast<uint32_t>(index))];
				points[index] = twin + (random.NextBool() ? size * 1.0e-6f : glm::vec3(0.0f));
				continue;
			}
			for (int axis = 0; axis < 3; ++axis)
			{
				const float at = random.RangeFloat(-1.0f, 1.0f);
				points[index][axis] = (grid ? std::round(at) : at) * size[axis];
			}
		}
		return points;
	}

	// The first number that is not finite in any component of the world, apart from the field under attack.
	[[nodiscard]] std::string FindBrokenNumber(World& world, UUID victim, const FieldInfo& attacked)
	{
		for (const auto [handle, id] : world.View<IDComponent>().each())
		{
			for (const ComponentInfo* info : world.GetTypeRegistry().GetComponents())
			{
				const void* component = info->IsTag() ? nullptr : info->GetRaw(world, handle);
				if (component == nullptr)
				{
					continue;
				}
				for (const FieldInfo& field : info->GetFields())
				{
					if (id.ID == victim && &field == &attacked)
					{
						continue;
					}
					FieldValue value = field.GetValue(component);
					for (size_t number = 0; number < CountNumbers(value); ++number)
					{
						if (!std::isfinite(*FindNumber(value, number)))
						{
							return std::format("{}.{} of {}", info->GetName(), field.Name, id.ID.ToString());
						}
					}
				}
			}
		}
		return {};
	}
}

TEST_CASE("Physics: hulls and meshes of bad geometry become a body or a problem" * doctest::test_suite("slow"))
{
	const ScopedLogCapture quiet;
	const uint32_t asserts = PhysicsWorld::GetAssertCount();
	const auto vfs = CreateRef<VFS>();
	REQUIRE(vfs->Mount("", CreateRef<MemoryMount>()));
	AssetManager assets(vfs, { "Assets" }, PhysicsTestTypes());
	PhysicsSetup setup;
	setup.WorkerThreads = 0;
	setup.Assets = &assets;
	Random random(13);
	int bodies = 0;
	constexpr int Rounds = 400;
	for (int round = 0; round < Rounds; ++round)
	{
		CAPTURE(round);
		const std::vector<glm::vec3> points = MakePoints(random);
		MeshData data;
		data.Positions = points;
		data.Indices.resize(size_t(3) * (1 + random.NextBounded(40)));
		for (uint32_t& index : data.Indices)
		{
			index = random.NextBounded(static_cast<uint32_t>(points.size()));
		}
		data.Materials = { AssetHandle() };
		Submesh& all = data.Submeshes.emplace_back();
		all.IndexCount = static_cast<uint32_t>(data.Indices.size());
		all.VertexCount = static_cast<uint32_t>(points.size());
		REQUIRE(data.Validate());
		const AssetHandle mesh((uint64_t(1) << 40) + static_cast<uint64_t>(round));
		assets.RegisterBuiltinAsset(
			mesh, AssetType::Mesh, std::format("test:{}", round), [&data] { return CreateRef<MeshSource>(data); });

		PhysicsScene scene(setup);
		scene.Floor();
		Entity hull = scene.Add("Hull", { 0.0f, 1.0f, 0.0f });
		hull.AddComponent<ConvexHullColliderComponent>().Points = points;
		hull.AddComponent<RigidBodyComponent>();
		Entity ground = scene.Add("Ground", { 1000.0f, 0.0f, 0.0f });
		ground.AddComponent<MeshColliderComponent>().Mesh = mesh;
		Entity ball = scene.Sphere("Ball", { 1000.0f, 0.4f, 0.0f }, 0.5f);
		scene.Tick(10);

		const size_t made = scene.Physics().GetBodyCount() - 2; // the floor and the ball
		CHECK(made + scene.Physics().GetProblems().size() == 2);
		bodies += static_cast<int>(made);
		for (const Entity entity : { hull, ground, ball })
		{
			CHECK(std::isfinite(glm::length(Position(entity))));
		}
		REQUIRE(PhysicsWorld::GetAssertCount() == asserts);
	}
	// Both ways are taken.
	CHECK(bodies > Rounds);
	CHECK(bodies < 2 * Rounds);
}

TEST_CASE("Physics: a body like a needle turns the way it is pushed")
{
	// A hull 10 km long: the moment about its axis is lost in the rounding of its inertia, and came out negative.
	const uint32_t asserts = PhysicsWorld::GetAssertCount();
	PhysicsSetup setup;
	setup.Settings.Gravity = glm::vec3(0.0f);
	PhysicsScene scene(setup);
	Entity needle = scene.Add("Needle", glm::vec3(0.0f));
	needle.AddComponent<ConvexHullColliderComponent>().Points = {
		{ 10000.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f, 1.0f }
	};
	needle.AddComponent<RigidBodyComponent>();
	scene.Tick();
	const glm::vec3 axis(1.0f, 0.0f, 0.0f);
	CHECK(scene.Physics().GetCommands().AddAngularImpulse(needle.GetUUID(), axis * 1.0e4f));
	scene.Tick();
	CHECK(glm::dot(needle.GetComponent<RigidBodyComponent>().AngularVelocity, axis) > 0.0f);
	CHECK(PhysicsWorld::GetAssertCount() == asserts);
}

TEST_CASE("Physics: a long beam keeps its small inertia about its axis")
{
	PhysicsSetup setup;
	setup.Settings.Gravity = glm::vec3(0.0f);
	PhysicsScene scene(setup);
	Entity beam = scene.Box("Beam", glm::vec3(0.0f), { 5.0f, 0.05f, 0.05f });
	beam.GetComponent<RigidBodyComponent>().Mass = 60.0f;
	beam.GetComponent<RigidBodyComponent>().AngularDamping = 0.0f;
	scene.Tick();
	CHECK(scene.Physics().GetCommands().AddAngularImpulse(beam.GetUUID(), { 0.1f, 0.0f, 0.0f }));
	scene.Tick();
	// 60 kg * (0.1^2 + 0.1^2) / 12 = 0.1 kg m^2
	CHECK(beam.GetComponent<RigidBodyComponent>().AngularVelocity.x == doctest::Approx(1.0f).epsilon(0.01));
}

TEST_CASE("Physics: no number in a component can break the simulation" * doctest::test_suite("slow"))
{
	const ScopedLogCapture quiet;
	const uint32_t asserts = PhysicsWorld::GetAssertCount();
	PhysicsSetup setup;
	setup.WorkerThreads = 0;
	int attacks = 0;
	for (const Victim& victim : MakeVictims())
	{
		CAPTURE(victim.Name);
		for (const std::string& componentName : victim.Components)
		{
			const ComponentInfo* info = PhysicsTestTypes().FindComponent(componentName);
			REQUIRE(info != nullptr);
			for (const FieldInfo& field : info->GetFields())
			{
				CAPTURE(componentName);
				CAPTURE(field.Name);
				PhysicsScene untouched(setup);
				untouched.Floor();
				const size_t numbers = CountNumbers(field.GetValue(info->GetRaw(victim.Make(untouched))));
				untouched.Tick();
				PhysicsScene running(setup); // takes one blow after the other
				running.Floor();
				Entity survivor = victim.Make(running);
				running.Tick(3);

				const auto attack = [&](PhysicsScene& scene, Entity entity, size_t number, float hostile) {
					++attacks;
					const FieldValue before = field.GetValue(info->GetRaw(entity));
					FieldValue changed = before;
					*FindNumber(changed, number) = hostile;
					REQUIRE(field.SetValue(info->GetRaw(entity), changed));
					scene.Tick(3);
					REQUIRE(FindBrokenNumber(*scene.Scene, entity.GetUUID(), field) == "");
					REQUIRE(PhysicsWorld::GetAssertCount() == asserts);

					// Mended, it is simulated like before.
					REQUIRE(field.SetValue(info->GetRaw(entity), before));
					scene.Tick(2);
					REQUIRE(scene.Physics().GetBodyCount() == untouched.Physics().GetBodyCount());
					REQUIRE(FindBrokenNumber(*scene.Scene, UUID(), field) == "");
					REQUIRE(PhysicsWorld::GetAssertCount() == asserts);
				};
				for (size_t number = 0; number < numbers; ++number)
				{
					CAPTURE(number);
					for (const float hostile : HostileValues)
					{
						CAPTURE(hostile);
						PhysicsScene fresh(setup);
						fresh.Floor();
						attack(fresh, victim.Make(fresh), number, hostile);
						attack(running, survivor, number, hostile);
					}
				}
			}
		}
	}
	CHECK(attacks > 2000);
}
