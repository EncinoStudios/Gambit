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
				expected = "---@field " + name.substr(name.find('.') + 1)
					+ (entry->Signature.starts_with(name + "?:") ? "? " : " ");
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
	CHECK(
		Contains(api, "---@param component `T`Component|ComponentName\n---@return T?\nfunction Entity:Get(component)"));
	CHECK(Contains(api, "function World:Query(a, b, c, d, e, f, g, h, ...) end"));
	CHECK(Contains(api, "---@enum Key\nKey = {\n"));
	CHECK(Contains(api, "\tSpace = "));
	CHECK(Contains(api, "---@param values? table"));
	CHECK(Contains(api, "---@field Run fun(t: TestContext) "));
	CHECK(Contains(api, "---@field Timeout? integer "));
	CHECK(Contains(api, "---@operator mul(Vec3|number): Vec3"));

	const std::string& components = files[1].Content;
	for (const ComponentInfo* info : registries.Types.GetComponents())
	{
		CHECK_MESSAGE(Contains(components, "---@class " + info->GetName() + "Component"), info->GetName());
	}
	CHECK(Contains(components, "---@field Translation Vec3"));
	CHECK(Contains(components, "---@alias ComponentName\n"));
	CHECK(Contains(components, "---| \"Transform\"\n"));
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

TEST_CASE("Scripting: a module's API entries bring their own annotations, values and declarations to the stubs")
{
	ApiRegistry api;
	api.RegisterBinder("Physics", [](ScriptBindingContext&) {});
	api.Document("RayHit", ApiEntryKind::Type, "RayHit", "What a ray met.").Annotations = {
		"operator unm: RayHit",
		"field [string] any",
	};
	api.Document("RayHit.Tag", ApiEntryKind::Property, "RayHit.Tag?: table<string, fun(): integer>", "Its tag.");
	api.Document("Layer", ApiEntryKind::Constant, "Layer", "The layers.").Values = { { "Static", 0 }, { "Moving", 3 } };
	api.Document(
		   "Cast", ApiEntryKind::Function, "Cast(filter?: fun(a: table<string, integer>, b: any): boolean, n: integer)",
		   "Casts.")
		.Annotations = { "overload fun(n: integer)" };
	api.Document("Pick", ApiEntryKind::Function, "Pick(name: string) -> any", "Picks.").Stub =
		"---@generic T\n---@param name `T`\n---@return T\nfunction Pick(name) end";
	CHECK(api.Find("Layer")->Module == "Physics");

	const TypeRegistry types;
	const std::string stubs = GenerateLuaStubs(api, types)[0].Content;
	CHECK(Contains(stubs, "---@operator unm: RayHit\n---@field [string] any\n"));
	CHECK(Contains(stubs, "---@field Tag? table<string, fun(): integer> Its tag."));
	CHECK(Contains(stubs, "---@enum Layer\nLayer = {\n\tStatic = 0,\n\tMoving = 3,\n}\n"));
	CHECK(Contains(stubs, "---@param filter? fun(a: table<string, integer>, b: any): boolean\n---@param n integer\n"));
	CHECK(Contains(stubs, "---@overload fun(n: integer)\nfunction Cast(filter, n) end\n"));
	CHECK(Contains(stubs, "---@param name `T`\n---@return T\nfunction Pick(name) end\n"));
	CHECK_FALSE(Contains(stubs, "---@param name string"));
	CHECK(Contains(GenerateLuaApiReference(api, types), "Values: `Static`, `Moving`."));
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
