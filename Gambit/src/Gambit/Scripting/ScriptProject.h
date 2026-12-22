#pragma once

#include "Gambit/Core/Base.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Scripting/ScriptEngine.h"

#include <span>
#include <string>
#include <vector>

// How every host runs the scripts of a project (D-041): when the project opens, their component declarations are
// registered so that scenes keep the data of script components; every simulation of a scene gets an engine of its own.

namespace Gambit
{
	class Project;
	class TypeRegistry;
	class World;

	// What the project-open step found.
	struct ScriptSchemaLoad
	{
		std::vector<std::string> Components; // the script components that this load registered, sorted
		std::vector<ScriptError> Errors;     // scripts that failed; their other components are registered
	};

	// Runs the project's scripts in schema mode, which registers the components they declare in `types` (the project's
	// registry) and runs no system or test. Failures are logged and returned, not fatal: tools still open the project,
	// and refuse to save scenes whose data they could not read (SceneDocument::DroppedOnLoad).
	[[nodiscard]] ScriptSchemaLoad LoadProjectScriptSchemas(const Project& project, TypeRegistry& types);
	// Unregisters what LoadProjectScriptSchemas registered. No world that uses the components may be iterating them;
	// their instances are removed (TypeRegistry::UnregisterDynamicComponent).
	void UnloadProjectScriptSchemas(TypeRegistry& types, std::span<const std::string> components);

	// Gives `world` a script engine with every script of the project and adds its systems (AttachToWorld). Fails when a
	// script fails to load or a system cannot be added. The engine reads the project's files and assets: the world
	// must not outlive the project.
	[[nodiscard]] Result<void> AttachProjectScripts(const Project& project, World& world);
}
