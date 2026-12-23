#include "Physics/PhysicsTestSupport.h"

#include "Gambit/Math/Random.h"
#include "Gambit/Serialization/EntityData.h"
#include "TestSupport.h"

#include <algorithm>
#include <iterator>

using namespace Gambit;
using namespace Gambit::Tests;

// Random gameplay on a small world full of bodies: anything that a script may do to entities and components, in any
// order. What physics keeps between ticks (which entities make bodies, where they were, who sleeps) must never show.

namespace
{
	constexpr int MaxStressEntities = 60;

	class Gameplay
	{
	public:
		explicit Gameplay(uint64_t seed) { m_Random.Seed(seed); }

		// Does the same to every world, whose entities have the same UUIDs.
		void Act(std::span<World* const> worlds)
		{
			const int actions = m_Random.RangeInt(0, 5);
			for (int action = 0; action < actions; ++action)
			{
				const int kind = m_Random.RangeInt(0, 23);
				const UUID entity = Pick();
				const UUID other = Pick();
				const uint64_t seed = m_Random.NextU32();
				for (World* world : worlds)
				{
					Random random;
					random.Seed(seed);
					Do(*world, kind, entity, other, random);
				}
				if (kind <= 3 && m_Entities.size() < MaxStressEntities)
				{
					m_Entities.emplace_back(m_Next++);
				}
			}
			std::erase_if(m_Entities, [&worlds](UUID id) { return !worlds[0]->TryGetEntity(id); });
		}

	private:
		[[nodiscard]] UUID Pick()
		{
			return m_Entities.empty()
				? UUID()
				: m_Entities[static_cast<size_t>(m_Random.RangeInt(0, static_cast<int32_t>(m_Entities.size()) - 1))];
		}

		static glm::vec3 Vector(Random& random, float size)
		{
			const float x = random.RangeFloat(-size, size);
			const float y = random.RangeFloat(-size, size);
			return { x, y, random.RangeFloat(-size, size) };
		}

		static void AddCollider(Entity entity, Random& random)
		{
			switch (random.RangeInt(0, 4))
			{
				case 0:
					entity.AddOrReplaceComponent<BoxColliderComponent>().HalfExtents =
						glm::abs(Vector(random, 0.6f)) + glm::vec3(0.1f);
					break;
				case 1:
					entity.AddOrReplaceComponent<SphereColliderComponent>().Radius = random.RangeFloat(0.2f, 0.6f);
					break;
				case 2:
					entity.AddOrReplaceComponent<CapsuleColliderComponent>().Offset = Vector(random, 0.5f);
					break;
				case 3:
					entity.AddOrReplaceComponent<CylinderColliderComponent>().HalfHeight =
						random.RangeFloat(0.1f, 1.0f);
					break;
				default:
					entity.AddOrReplaceComponent<ConvexHullColliderComponent>().Points = {
						{ 0.0f, 0.5f, 0.0f }, { 0.5f, -0.5f, 0.5f }, { -0.5f, -0.5f, 0.5f }, { 0.0f, -0.5f, -0.5f }
					};
					break;
			}
		}

		static BodyType Type(Random& random)
		{
			return std::array{ BodyType::Dynamic, BodyType::Dynamic, BodyType::Kinematic,
				               BodyType::Static }[static_cast<size_t>(random.RangeInt(0, 3))];
		}

		template<typename Component>
		static void Remove(Entity entity)
		{
			if (entity.HasComponent<Component>())
			{
				entity.RemoveComponent<Component>();
			}
		}

		void Do(World& world, int kind, UUID id, UUID otherId, Random& random) const
		{
			Entity entity = world.TryGetEntity(id);
			const Entity other = world.TryGetEntity(otherId);
			if (kind <= 3)
			{
				if (m_Entities.size() < MaxStressEntities)
				{
					Entity added = world.CreateEntityWithUUID(UUID(m_Next), "Thing");
					added.AddComponent<TransformComponent>().Translation =
						Vector(random, 4.0f) + glm::vec3(0.0f, 5.0f, 0.0f);
					AddCollider(added, random);
					if (random.RangeInt(0, 2) != 0)
					{
						added.AddComponent<RigidBodyComponent>().Type = Type(random);
					}
					if (other && random.RangeInt(0, 1) == 0)
					{
						added.GetComponent<TransformComponent>().Translation = Vector(random, 1.5f);
						static_cast<void>(world.SetParent(added, other));
					}
				}
				return;
			}
			if (!entity)
			{
				return;
			}
			auto* transform = entity.TryGetComponent<TransformComponent>();
			auto* body = entity.TryGetComponent<RigidBodyComponent>();
			switch (kind)
			{
				case 4:
					world.DestroyEntity(entity);
					break;
				case 5:
				case 6:
					// Refused for a parent below the entity.
					static_cast<void>(world.SetParent(entity, other, random.RangeInt(0, 1) == 0));
					break;
				case 7:
					static_cast<void>(world.SetParent(entity, {}, true));
					break;
				case 8:
					if (entity.HasComponent<DisabledComponent>())
					{
						entity.RemoveComponent<DisabledComponent>();
					}
					else
					{
						entity.AddComponent<DisabledComponent>();
					}
					break;
				case 9:
				case 10:
					if (transform != nullptr)
					{
						transform->Translation += Vector(random, 1.0f);
					}
					break;
				case 11:
					if (transform != nullptr)
					{
						transform->Rotation = glm::normalize(glm::quat(1.0f, Vector(random, 1.0f)));
						transform->Scale = glm::abs(Vector(random, 0.5f)) + glm::vec3(0.6f);
					}
					break;
				case 12:
					if (transform != nullptr)
					{
						entity.RemoveComponent<TransformComponent>();
					}
					else
					{
						entity.AddComponent<TransformComponent>().Translation = Vector(random, 3.0f);
					}
					break;
				case 13:
					AddCollider(entity, random);
					break;
				case 14:
					Remove<BoxColliderComponent>(entity);
					Remove<SphereColliderComponent>(entity);
					break;
				case 15:
					if (body != nullptr)
					{
						entity.RemoveComponent<RigidBodyComponent>();
					}
					else
					{
						entity.AddComponent<RigidBodyComponent>().Type = Type(random);
					}
					break;
				case 16:
					if (body != nullptr)
					{
						body->Type = Type(random);
						body->Friction = random.RangeFloat(0.0f, 1.0f);
						body->IsSensor = random.RangeInt(0, 4) == 0;
						body->LockRotation.X = random.RangeInt(0, 1) == 0;
						body->GravityFactor = random.RangeFloat(-0.2f, 1.0f);
					}
					break;
				case 17:
					if (body != nullptr)
					{
						body->LinearVelocity = Vector(random, 5.0f);
						body->AngularVelocity = Vector(random, 5.0f);
					}
					break;
				case 18:
				{
					auto& joint = entity.AddOrReplaceComponent<FixedJointComponent>();
					joint.ConnectedEntity = otherId;
					joint.CollideConnected = random.RangeInt(0, 1) == 0;
					joint.BreakForce = random.RangeFloat(0.0f, 20000.0f);
					break;
				}
				case 19:
				{
					auto& joint = entity.AddOrReplaceComponent<DistanceJointComponent>();
					joint.ConnectedEntity = otherId;
					joint.MinDistance = 0.0f;
					joint.MaxDistance = random.RangeFloat(0.5f, 4.0f);
					break;
				}
				case 20:
					Remove<FixedJointComponent>(entity);
					Remove<DistanceJointComponent>(entity);
					break;
				case 21:
					if (entity.HasComponent<CharacterControllerComponent>())
					{
						entity.RemoveComponent<CharacterControllerComponent>();
					}
					else if (random.RangeInt(0, 3) == 0)
					{
						entity.AddComponent<CharacterControllerComponent>().DesiredVelocity = Vector(random, 3.0f);
					}
					break;
				default:
					static_cast<void>(PhysicsWorld::Find(world)->GetCommands().AddImpulse(id, Vector(random, 2000.0f)));
					break;
			}
		}

		Random m_Random;
		uint64_t m_Next = 1000;
		std::vector<UUID> m_Entities;
	};

	// The state that no component shows: which bodies there are, where, and whether they sleep.
	struct HiddenState
	{
		size_t Bodies = 0;
		size_t Joints = 0;
		size_t Characters = 0;
		std::vector<UUID> Awake;
		std::vector<std::pair<UUID, float>> Rays;

		explicit HiddenState(World& world)
		{
			const PhysicsWorld& physics = *PhysicsWorld::Find(world);
			Bodies = physics.GetBodyCount();
			Joints = physics.GetJointCount();
			Characters = physics.GetCharacterCount();
			for (const auto [handle, id] : world.View<IDComponent>().each())
			{
				if (physics.IsAwake(id.ID))
				{
					Awake.push_back(id.ID);
				}
			}
			std::ranges::sort(Awake);
			QueryFilter all;
			all.IncludeSensors = true;
			for (int ray = 0; ray < 49; ++ray)
			{
				const glm::vec3 origin(static_cast<float>(ray % 7) - 3.1f, 12.0f, static_cast<float>(ray / 7) - 3.1f);
				if (const auto hit = physics.Raycast(origin, { 0.0f, -1.0f, 0.0f }, 20.0f, all))
				{
					Rays.emplace_back(hit->Entity, hit->Distance);
				}
			}
		}

		// What differs, for the message of a failed comparison; empty when nothing does.
		[[nodiscard]] std::string Difference(const HiddenState& other) const
		{
			std::string text;
			if (Bodies != other.Bodies || Joints != other.Joints || Characters != other.Characters)
			{
				text += std::format(
					"bodies {} {}, joints {} {}, characters {} {}; ", Bodies, other.Bodies, Joints, other.Joints,
					Characters, other.Characters);
			}
			std::vector<UUID> awake;
			std::ranges::set_symmetric_difference(Awake, other.Awake, std::back_inserter(awake));
			for (const UUID entity : awake)
			{
				text += std::format("{} is awake in one only; ", entity.ToString());
			}
			if (Rays != other.Rays)
			{
				text += "rays hit something else";
			}
			return text;
		}
	};

	// The first entity that is not the same in both worlds, for the message of a failed comparison.
	std::string FirstDifference(World& a, World& b)
	{
		for (const auto [handle, id] : a.GetRegistry().view<IDComponent>().each())
		{
			const Entity first = a.TryGetEntity(id.ID);
			const Entity second = b.TryGetEntity(id.ID);
			for (const ComponentInfo* info : a.GetTypeRegistry().GetComponents())
			{
				const void* one = info->GetRaw(a, first.GetHandle());
				const void* other = info->GetRaw(b, second.GetHandle());
				if ((one == nullptr) != (other == nullptr))
				{
					return std::format("{} of {} is in one only", info->GetName(), id.ID.ToString());
				}
				if (one != nullptr)
				{
					const Result<Json> left = ComponentToJson(*info, one);
					const Result<Json> right = ComponentToJson(*info, other);
					if (left && right && *left != *right)
					{
						return std::format(
							"{} of {}: {} and {}", info->GetName(), id.ID.ToString(), left->dump(), right->dump());
					}
				}
			}
		}
		return "something apart from the components";
	}

	Scope<World> CopyOf(const World& world)
	{
		Scope<World> copy = World::Copy(world);
		PhysicsScene::Attach(*copy);
		return copy;
	}
}

TEST_CASE(
	"Physics: random gameplay goes the same way in the world, its copies and their copies"
	* doctest::test_suite("slow"))
{
	const ScopedLogCapture quiet; // random content has problems
	int awake = 0;
	size_t most = 0;
	// 30, 38 and 46 once let the history of the broad phase trees decide who wakes and where a character goes.
	for (const uint64_t seed : { 30ull, 38ull, 46ull })
	{
		CAPTURE(seed);
		PhysicsSetup setup;
		setup.WorkerThreads = static_cast<int32_t>(seed % 3);
		PhysicsScene scene(setup);
		scene.Floor(8.0f);
		Gameplay gameplay(seed);
		std::vector<Scope<World>> copies;
		for (int tick = 0; tick < 360; ++tick)
		{
			CAPTURE(tick);
			std::vector<World*> worlds = { scene.Scene.get() };
			std::ranges::transform(copies, std::back_inserter(worlds), [](const auto& copy) { return copy.get(); });
			gameplay.Act(worlds);
			// A copy that lives for this tick only reads all components anew.
			const Scope<World> fresh = CopyOf(*scene.Scene);
			worlds.push_back(fresh.get());
			for (World* world : worlds)
			{
				world->Tick(TimeStep(PhysicsDelta));
			}
			const uint64_t hash = scene.Scene->ComputeStateHash();
			const HiddenState hidden(*scene.Scene);
			for (size_t world = 1; world < worlds.size(); ++world)
			{
				CAPTURE(world);
				if (worlds[world]->ComputeStateHash() != hash)
				{
					FAIL(FirstDifference(*scene.Scene, *worlds[world]));
				}
				REQUIRE(HiddenState(*worlds[world]).Difference(hidden) == "");
			}
			awake += static_cast<int>(hidden.Awake.size());
			most = std::max(most, hidden.Bodies);
			if (tick % 120 == 60)
			{
				copies.push_back(CopyOf(copies.empty() ? *scene.Scene : *copies.back()));
			}
		}
	}
	CHECK(awake > 5000); // the worlds were alive
	CHECK(most > 20);
}
