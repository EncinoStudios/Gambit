#pragma once

#include <string>
#include <vector>

namespace Gambit
{
	class ApiRegistry;
	class TypeRegistry;

	// A file that a generator produced, to be written below the directory the caller chooses.
	struct GeneratedFile
	{
		std::string Path; // relative, with forward slashes
		std::string Content;
	};

	// The generators of the script API's editor stubs and reference (D-041, D-096). Their output depends on nothing
	// but the registries: the same bytes on every platform and in every run (LF line endings, sorted).

	// LuaLS annotation files (`---@meta`): library/gambit.lua with everything the ApiRegistry documents and
	// library/components.lua with a class per component of the TypeRegistry, script components included.
	[[nodiscard]] std::vector<GeneratedFile> GenerateLuaStubs(const ApiRegistry& api, const TypeRegistry& types);
	// The .luarc.json that makes the Lua language server use those files for a project.
	[[nodiscard]] std::string GenerateLuaLanguageServerConfig();
	// The Markdown reference: every API entry by module, and the engine's components (script components belong to
	// projects and are left out).
	[[nodiscard]] std::string GenerateLuaApiReference(const ApiRegistry& api, const TypeRegistry& types);
}
