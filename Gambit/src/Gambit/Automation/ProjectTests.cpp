#include "gbpch.h"

#include "Gambit/Automation/ProjectTests.h"

#include "Gambit/Automation/EditorContext.h"

namespace Gambit
{
	LuaTestRunnerSpecification MakeLuaTestSpecification(EditorContext& context)
	{
		GB_CORE_ASSERT(context.GetProject() != nullptr, "tests belong to a project");
		LuaTestRunnerSpecification specification;
		specification.ProjectData = context.GetProject().get();
		specification.Types = &context.GetTypeRegistry();
		specification.CreateWorld =
			[&context](std::string_view scene, uint64_t seed, const ScriptAttachOptions& scripts) {
				if (scene.empty())
				{
					const World empty(context.GetTypeRegistry());
					return context.CreateSimulationWorld(empty, seed, scripts);
				}
				return context.CreateSimulationWorldFromFile(scene, seed, scripts);
			};
		return specification;
	}
}
