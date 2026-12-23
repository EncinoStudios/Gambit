#pragma once

#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/Systems/TransformSystem.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Physics/Components/PhysicsComponents.h"
#include "Gambit/Physics/PhysicsEvents.h"
#include "Gambit/Physics/PhysicsSystem.h"
#include "Gambit/Reflection/TypeRegistry.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace Gambit::Tests
{
	inline constexpr float PhysicsDelta = 1.0f / 60.0f;

	[[nodiscard]] inline TypeRegistry& PhysicsTestTypes()
	{
		static TypeRegistry* s_Registry = [] {
			static TypeRegistry registry;
			RegisterEngineTypes(registry);
			return &registry;
		}();
		return *s_Registry;
	}

	// A world with physics, ticked at 60 Hz, and the shortest way to put bodies into it.
	struct PhysicsScene
	{
		Scope<World> Scene;

		explicit PhysicsScene(PhysicsSetup setup = {}, TypeRegistry& types = PhysicsTestTypes())
			: Scene(CreateScope<World>(types))
		{
			Attach(*Scene, setup);
		}

		static void Attach(World& world, const PhysicsSetup& setup = {})
		{
			REQUIRE(world.GetScheduler().AddSystem(CreateScope<TransformSystem>()));
			REQUIRE(AttachPhysics(world, setup));
		}

		[[nodiscard]] PhysicsWorld& Physics() const { return *PhysicsWorld::Find(*Scene); }

		Entity Add(std::string_view name, const glm::vec3& position)
		{
			Entity entity = Scene->CreateEntity(name);
			entity.AddComponent<TransformComponent>().Translation = position;
			return entity;
		}

		Entity
		Box(std::string_view name, const glm::vec3& position, const glm::vec3& halfExtents,
		    BodyType type = BodyType::Dynamic)
		{
			Entity entity = Add(name, position);
			entity.AddComponent<BoxColliderComponent>().HalfExtents = halfExtents;
			entity.AddComponent<RigidBodyComponent>().Type = type;
			return entity;
		}

		Entity Sphere(std::string_view name, const glm::vec3& position, float radius, BodyType type = BodyType::Dynamic)
		{
			Entity entity = Add(name, position);
			entity.AddComponent<SphereColliderComponent>().Radius = radius;
			entity.AddComponent<RigidBodyComponent>().Type = type;
			return entity;
		}

		// A static floor whose top is at height 0.
		Entity Floor(float halfSize = 50.0f)
		{
			return Box("Floor", { 0.0f, -0.5f, 0.0f }, { halfSize, 0.5f, halfSize }, BodyType::Static);
		}

		void Tick(int count = 1)
		{
			for (int i = 0; i < count; ++i)
			{
				Scene->Tick(TimeStep(PhysicsDelta));
			}
		}

		// The events of the last tick (they become View() at the start of the next).
		template<typename E>
		[[nodiscard]] std::vector<E> Events() const
		{
			const auto view = Scene->Events<E>().ViewCurrent();
			return { view.begin(), view.end() };
		}
	};

	[[nodiscard]] inline glm::vec3 Position(Entity entity)
	{
		return entity.GetComponent<TransformComponent>().Translation;
	}
}
