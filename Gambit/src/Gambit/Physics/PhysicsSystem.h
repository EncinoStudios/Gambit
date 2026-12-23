#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/ECS/System.h"
#include "Gambit/Physics/PhysicsWorld.h"

#include <string_view>

namespace Gambit
{
	class World;

	// Steps the world's PhysicsWorld once per tick in the Physics phase (D-024). Added by AttachPhysics.
	class PhysicsSystem final : public ISystem
	{
	public:
		static constexpr std::string_view Name = "PhysicsSystem";

		[[nodiscard]] std::string_view GetName() const override { return Name; }
		[[nodiscard]] SystemPhase GetPhase() const override { return SystemPhase::Physics; }

		// The bodies of a world exist before its first system runs (D-103).
		void OnCreate(World& world) override;
		void OnUpdate(World& world, TimeStep timeStep) override;
	};

	// The one way a host makes a simulation world physical: gives it a PhysicsWorld (keeping the one a copy of a
	// simulated world already has) and the PhysicsSystem. Call it before systems that query are added.
	[[nodiscard]] Result<void> AttachPhysics(World& world, const PhysicsSetup& setup);
}
