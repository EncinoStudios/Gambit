#include "gbpch.h"

#include "Gambit/Scripting/ScriptProject.h"

#include "Gambit/ECS/World.h"
#include "Gambit/Project/Project.h"
#include "Gambit/Reflection/TypeRegistry.h"

#include <set>

namespace Gambit
{
	namespace
	{
		// The engine of `project`, without a world (schema mode) or for one.
		Result<Ref<ScriptEngine>>
		CreateProjectEngine(const Project& project, TypeRegistry& types, World* world, const ScriptLimits& limits = {})
		{
			ScriptEngineSpecification specification;
			specification.Limits = limits;
			specification.Mode = world != nullptr ? ScriptMode::Simulation : ScriptMode::Schema;
			specification.Scene = world;
			specification.Types = &types;
			specification.Files = &project.GetVFS();
			specification.Assets = &project.GetAssets();
			specification.ScriptsDirectory = project.GetSettings().Directories.Scripts;
			if (project.GetVFS().Exists(project.GetSettings().InputActionsPath))
			{
				Result<InputActions> actions = project.LoadInputActions();
				if (!actions)
				{
					return actions.GetError();
				}
				specification.Actions = CreateRef<const InputActions>(std::move(*actions));
			}
			return ScriptEngine::Create(std::move(specification));
		}

		std::set<std::string> ComponentNames(const TypeRegistry& types)
		{
			std::set<std::string> names;
			for (const ComponentInfo* info : types.GetComponents())
			{
				if (info->IsDynamic())
				{
					names.insert(info->GetName());
				}
			}
			return names;
		}
	}

	ScriptSchemaLoad LoadProjectScriptSchemas(const Project& project, TypeRegistry& types)
	{
		ScriptSchemaLoad load;
		const std::set<std::string> before = ComponentNames(types);
		Result<Ref<ScriptEngine>> engine = CreateProjectEngine(project, types, nullptr);
		if (!engine)
		{
			ScriptError error;
			error.Message = engine.GetError().Message;
			error.Context = "loading the project's scripts";
			GB_CORE_ERROR("[script] {}: {}", error.Context, error.Message);
			load.Errors.push_back(std::move(error));
			return load;
		}
		// Every failure is logged and kept by the engine.
		static_cast<void>((*engine)->LoadScripts());
		load.Errors.assign((*engine)->GetErrors().begin(), (*engine)->GetErrors().end());
		std::ranges::set_difference(ComponentNames(types), before, std::back_inserter(load.Components));
		return load;
	}

	void UnloadProjectScriptSchemas(TypeRegistry& types, std::span<const std::string> components)
	{
		for (const std::string& name : components)
		{
			if (const Result<void> removed = types.UnregisterDynamicComponent(name); !removed)
			{
				GB_CORE_ERROR("cannot unregister the script component '{}': {}", name, removed.GetError().Message);
			}
		}
	}

	Result<void> AttachProjectScripts(const Project& project, World& world, const ScriptAttachOptions& options)
	{
		Result<Ref<ScriptEngine>> engine =
			CreateProjectEngine(project, world.GetTypeRegistry(), &world, options.Limits);
		if (!engine)
		{
			return engine.GetError();
		}
		if (Result<void> loaded = (*engine)->LoadScripts(); !loaded)
		{
			return loaded;
		}
		const size_t projectSystems = (*engine)->GetSystems().size();
		if (options.IncludeTests)
		{
			if (Result<void> loaded = (*engine)->LoadScripts(ProjectTestsDirectory); !loaded)
			{
				return loaded;
			}
		}
		(*engine)->FinishLoading();
		return (*engine)->AttachToWorld([&](const ScriptSystemDeclaration& system) {
			const auto index = static_cast<size_t>(&system - (*engine)->GetSystems().data());
			return index < projectSystems || system.Location.File == options.TestFile;
		});
	}

	Result<Ref<ScriptEngine>>
	DiscoverProjectTests(const Project& project, TypeRegistry& types, const ScriptLimits& limits)
	{
		Result<Ref<ScriptEngine>> engine = CreateProjectEngine(project, types, nullptr, limits);
		if (engine)
		{
			// Every failure is logged and kept by the engine.
			static_cast<void>((*engine)->LoadScripts());
			static_cast<void>((*engine)->LoadScripts(ProjectTestsDirectory));
		}
		return engine;
	}
}
