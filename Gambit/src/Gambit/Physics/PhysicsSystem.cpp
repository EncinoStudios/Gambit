#include "gbpch.h"

#include "Gambit/Physics/PhysicsSystem.h"

#include "Gambit/ECS/World.h"

namespace Gambit
{
	void PhysicsSystem::OnCreate(World& world)
	{
		// Makes the bodies of the level that is there. A copy already has those of its original and must not be touched
		// between the ticks: what gameplay changed since is applied by the next step in both alike (D-101).
		PhysicsWorld* physics = PhysicsWorld::Find(world);
		if (physics != nullptr && !physics->IsSynced())
		{
			physics->Sync(world);
		}
	}

	void PhysicsSystem::OnUpdate(World& world, TimeStep timeStep)
	{
		if (PhysicsWorld* physics = PhysicsWorld::Find(world))
		{
			physics->Step(world, timeStep.GetSeconds());
		}
	}

	Result<void> AttachPhysics(World& world, const PhysicsSetup& setup)
	{
		if (PhysicsWorld::Find(world) == nullptr)
		{
			if (Result<void> valid = ValidatePhysicsSettings(setup.Settings); !valid)
			{
				return valid;
			}
			world.SetResource(CreateScope<PhysicsWorld>(setup));
		}
		return world.GetScheduler().AddSystem(CreateScope<PhysicsSystem>());
	}
}
