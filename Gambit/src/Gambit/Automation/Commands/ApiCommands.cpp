#include "gbpch.h"

#include "Gambit/Automation/BuiltinCommands.h"
#include "Gambit/Automation/Commands/CommandSupport.h"
#include "Gambit/Scripting/ApiDocGenerator.h"
#include "Gambit/Scripting/ApiRegistry.h"

namespace Gambit::Commands
{
	namespace
	{
		using namespace CommandSupport;

		CommandResult ApiStubs(EditorContext& context, const Json&)
		{
			Json files = Json::array();
			const auto add = [&](std::string_view path, std::string content) {
				Json file = Json::object();
				file["path"] = std::string(path);
				file["content"] = std::move(content);
				files.push_back(std::move(file));
			};
			for (GeneratedFile& file : GenerateLuaStubs(ApiRegistry::Get(), context.GetTypeRegistry()))
			{
				add(file.Path, std::move(file.Content));
			}
			add(".luarc.json", GenerateLuaLanguageServerConfig());
			Json data = Json::object();
			data["files"] = std::move(files);
			return CommandResult::Success(std::move(data));
		}

		CommandResult ApiDocs(EditorContext& context, const Json&)
		{
			Json data = Json::object();
			data["markdown"] = GenerateLuaApiReference(ApiRegistry::Get(), context.GetTypeRegistry());
			return CommandResult::Success(std::move(data));
		}
	}

	void RegisterApiCommands(CommandRegistry& registry)
	{
		RegisterOrDie(
			registry,
			CommandInfo{
				.Name = "api.stubs",
				.Summary = "Generate the LuaLS annotation files of the script API",
				.Description =
					"Returns the files that give a Lua language server completion and types for the engine API and the "
					"components, those of the open project included. `gambit api-stubs --out <dir>` writes them.",
				.ResultDescription = "{ files: [{ path, content }] }",
			},
			ApiStubs);
		RegisterOrDie(
			registry,
			CommandInfo{
				.Name = "api.docs",
				.Summary = "Generate the Markdown reference of the script API",
				.Description = "`gambit api-docs --out <file>` writes it (docs/api/Lua.md in the repository).",
				.ResultDescription = "{ markdown }",
			},
			ApiDocs);
	}
}
