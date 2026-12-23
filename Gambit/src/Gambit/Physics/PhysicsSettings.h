#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Math/Math.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Gambit
{
	class TypeRegistry;

	// Which layers the bodies of one layer may collide with. Two bodies collide when the rules of both layers allow it;
	// a layer without a rule collides with every layer.
	struct PhysicsCollisionRule
	{
		std::string Layer;
		std::vector<std::string> CollidesWith;
	};

	// The physics of a project ("Physics" in the .gproject file): gravity, the named collision layers and the
	// capacities of a physics world. Exceeding a capacity is an error that names the setting (D-101).
	struct PhysicsSettings
	{
		static constexpr size_t MaxLayers = 32;       // a query's layer mask has 32 bits
		static constexpr float MaxGravity = 10000.0f; // per axis

		glm::vec3 Gravity{ 0.0f, -9.81f, 0.0f }; // metres per second squared
		uint32_t CollisionSteps = 1;             // collision and integration steps per simulation tick
		std::vector<std::string> Layers{ "Default" };
		std::vector<PhysicsCollisionRule> Collisions; // empty: everything collides with everything
		uint32_t MaxBodies = 10240;
		uint32_t MaxBodyPairs = 65536;
		uint32_t MaxContactConstraints = 20480;
	};

	// Finite gravity, 1..MaxLayers distinct layer names, rules that name existing layers once, capacities in range.
	[[nodiscard]] Result<void> ValidatePhysicsSettings(const PhysicsSettings& settings);

	// Registers the structs "PhysicsCollisionRule" and "PhysicsSettings" (before "ProjectSettings", which holds them).
	void RegisterPhysicsSettingsTypes(TypeRegistry& registry);
}
