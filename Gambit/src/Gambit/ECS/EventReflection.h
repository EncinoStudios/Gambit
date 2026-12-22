#pragma once

#include "Gambit/Core/Assert.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Reflection/TypeRegistry.h"

#include <vector>

namespace Gambit
{
	// Makes the events of type E (World::Events<E>()) readable by name from scripts and tools: E must be a registered
	// struct (TypeRegistry::RegisterStruct, whose name becomes the event's name) and a WorldEvent (D-017). A module
	// that emits events calls this from its type registration function.
	template<WorldEvent E>
	void RegisterWorldEvent(TypeRegistry& registry)
	{
		const Ref<const StructInfo> info = registry.FindStruct<E>();
		GB_CORE_VERIFY(info != nullptr, "register the struct of a world event before the event");
		registry.AddEvent(info->GetName(), [raw = info.get()](World& world) {
			std::vector<StructValue> events;
			for (const E& event : world.Events<E>().View())
			{
				events.push_back(raw->Read(&event));
			}
			return events;
		});
	}
}
