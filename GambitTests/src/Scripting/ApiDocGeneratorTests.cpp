#include <doctest/doctest.h>

#include "Scripting/ScriptTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Core/FileSystem.h"
#include "Gambit/Reflection/TypeRegistry.h"
#include "Gambit/Scripting/ApiDocGenerator.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <cstdlib>
#include <string>
// The stubs and the reference that are generated from the registries (D-096). docs/api/Lua.md is compared byte for
// byte; GB_UPDATE_GOLDEN=1 rewrites it.

using namespace Gambit;

namespace
{
	struct Registries
	{
		ApiRegistry Api;
		TypeRegistry Types;

		Registries()
		{
			RegisterEngineScriptApi(Api);
			RegisterEngineTypes(Types);
		}
	};

	bool Contains(const std::string& text, const std::string& part)
	{
		return text.find(part) != std::string::npos;
	}
}

TEST_CASE("Scripting: the Lua stubs declare every API entry and a class per component")
{
	const Registries registries;
	const std::vector<GeneratedFile> files = GenerateLuaStubs(registries.Api, registries.Types);
	REQUIRE(files.size() == 2);
	CHECK(files[0].Path == "library/gambit.lua");
	CHECK(files[0].Content.starts_with("---@meta\n"));
	const std::string& api = files[0].Content;

	for (const ApiEntry* entry : registries.Api.GetEntries())
	{
		const std::string& name = entry->Name;
		std::string expected;
		switch (entry->Kind)
		{
			case ApiEntryKind::Function:
			case ApiEntryKind::Method:
				expected = "function " + name + "(";
				break;
			case ApiEntryKind::Property:
				expected = "---@field " + name.substr(name.find('.') + 1) + " ";
				break;
			case ApiEntryKind::Type:
				expected = "---@class " + name;
				break;
			case ApiEntryKind::Table:
				expected = "\n" + name + " = {}\n";
				break;
			case ApiEntryKind::Constant:
				expected = "\n" + name + " = ";
				break;
		}
		CHECK_MESSAGE(Contains(api, expected), name);
	}
	CHECK(Contains(api, "---@overload fun(self: Entity, component: \"Transform\"): TransformComponent?"));
	CHECK(Contains(api, "\tSpace = "));
	CHECK(Contains(api, "---@param values? table"));

	const std::string& components = files[1].Content;
	for (const ComponentInfo* info : registries.Types.GetComponents())
	{
		CHECK_MESSAGE(Contains(components, "---@class " + info->GetName() + "Component"), info->GetName());
	}
	CHECK(Contains(components, "---@field Translation Vec3"));
	CHECK(files[0].Content == GenerateLuaStubs(registries.Api, registries.Types)[0].Content);
	CHECK_FALSE(Contains(api, "\r"));

	// The stubs are Lua: the language server parses what the engine's Lua does.
	Tests::ScriptFixture fixture;
	lua_State* lua = fixture.Create().GetLuaState();
	for (const GeneratedFile& file : files)
	{
		CHECK_MESSAGE(
			luaL_loadbuffer(lua, file.Content.data(), file.Content.size(), file.Path.c_str()) == LUA_OK, file.Path,
			": ", lua_tostring(lua, -1));
		lua_pop(lua, 1);
	}
}

TEST_CASE("Scripting: docs/api/Lua.md is up to date")
{
	const Registries registries;
	const std::string generated = GenerateLuaApiReference(registries.Api, registries.Types);
	for (const ApiEntry* entry : registries.Api.GetEntries())
	{
		CHECK_MESSAGE(Contains(generated, "### " + entry->Name + "\n"), entry->Name);
	}

	const std::filesystem::path file = std::filesystem::path(GB_TEST_SOURCE_DIR) / "../../docs/api/Lua.md";
	if (std::getenv("GB_UPDATE_GOLDEN") != nullptr)
	{
		REQUIRE(FileSystem::CreateDirectories(file.parent_path()).HasValue());
		REQUIRE(FileSystem::WriteText(file, generated).HasValue());
	}
	const Result<std::string> committed = FileSystem::ReadText(file);
	REQUIRE_MESSAGE(committed.HasValue(), "docs/api/Lua.md is missing: run the test with GB_UPDATE_GOLDEN=1");
	CHECK_MESSAGE(
		*committed == generated,
		"docs/api/Lua.md is out of date: run `gambit api-docs --out docs/api/Lua.md` or GB_UPDATE_GOLDEN=1");
}
