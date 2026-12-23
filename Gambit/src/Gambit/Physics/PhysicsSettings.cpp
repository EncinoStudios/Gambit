#include "gbpch.h"

#include "Gambit/Physics/PhysicsSettings.h"

#include "Gambit/Reflection/TypeRegistry.h"

#include <set>

namespace Gambit
{
	namespace
	{
		constexpr uint32_t MaxCollisionSteps = 16;
		constexpr uint32_t MaxBodyCapacity = 1u << 20;
		constexpr uint32_t MaxPairCapacity = 1u << 22;
	}

	Result<void> ValidatePhysicsSettings(const PhysicsSettings& settings)
	{
		for (int axis = 0; axis < 3; ++axis)
		{
			if (!std::isfinite(settings.Gravity[axis])
			    || std::abs(settings.Gravity[axis]) > PhysicsSettings::MaxGravity)
			{
				return Error::Format("Physics.Gravity must be finite and at most {}", PhysicsSettings::MaxGravity);
			}
		}
		if (settings.CollisionSteps < 1 || settings.CollisionSteps > MaxCollisionSteps)
		{
			return Error::Format("Physics.CollisionSteps must be between 1 and {}", MaxCollisionSteps);
		}
		if (settings.MaxBodies < 1 || settings.MaxBodies > MaxBodyCapacity)
		{
			return Error::Format("Physics.MaxBodies must be between 1 and {}", MaxBodyCapacity);
		}
		if (settings.MaxBodyPairs < 4 || settings.MaxBodyPairs > MaxPairCapacity || settings.MaxContactConstraints < 4
		    || settings.MaxContactConstraints > MaxPairCapacity)
		{
			return Error::Format(
				"Physics.MaxBodyPairs and Physics.MaxContactConstraints must be between 4 and {}", MaxPairCapacity);
		}
		if (settings.Layers.empty() || settings.Layers.size() > PhysicsSettings::MaxLayers)
		{
			return Error::Format("Physics.Layers must name 1 to {} layers", PhysicsSettings::MaxLayers);
		}
		std::set<std::string_view> layers;
		for (const std::string& layer : settings.Layers)
		{
			if (layer.empty() || !layers.insert(layer).second)
			{
				return Error::Format("Physics.Layers: the name '{}' is empty or used twice", layer);
			}
		}
		std::set<std::string_view> ruled;
		for (const PhysicsCollisionRule& rule : settings.Collisions)
		{
			if (!layers.contains(rule.Layer) || !ruled.insert(rule.Layer).second)
			{
				return Error::Format("Physics.Collisions: '{}' is not a layer or has two rules", rule.Layer);
			}
			for (const std::string& other : rule.CollidesWith)
			{
				if (!layers.contains(other))
				{
					return Error::Format("Physics.Collisions: '{}' of '{}' is not a layer", other, rule.Layer);
				}
			}
		}
		return {};
	}

	void RegisterPhysicsSettingsTypes(TypeRegistry& registry)
	{
		registry.RegisterStruct<PhysicsCollisionRule>("PhysicsCollisionRule")
			.Field("Layer", &PhysicsCollisionRule::Layer)
			.Field("CollidesWith", &PhysicsCollisionRule::CollidesWith);

		registry.RegisterStruct<PhysicsSettings>("PhysicsSettings")
			.Field("Gravity", &PhysicsSettings::Gravity)
			.Field("CollisionSteps", &PhysicsSettings::CollisionSteps, Attr::Range{ 1.0, 16.0 })
			.Field("Layers", &PhysicsSettings::Layers, Attr::Tooltip{ "Named collision layers, at most 32" })
			.Field(
				"Collisions", &PhysicsSettings::Collisions,
				Attr::Tooltip{ "Layers without a rule collide with every layer" })
			.Field("MaxBodies", &PhysicsSettings::MaxBodies)
			.Field("MaxBodyPairs", &PhysicsSettings::MaxBodyPairs)
			.Field("MaxContactConstraints", &PhysicsSettings::MaxContactConstraints);
	}
}
