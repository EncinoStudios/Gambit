#include <doctest/doctest.h>

#include "Scripting/ScriptTestSupport.h"

#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/Bindings/TestContext.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <set>
#include <string>
#include <vector>

// Every name a script can reach is documented in the ApiRegistry, and every documented name exists (D-041): the
// documentation is what `gambit api-docs` and the editor stubs are generated from.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// Returns "Name" for every global the engine adds and "Name.member" for the members of its tables and objects.
	constexpr const char* Walk = R"lua(
local world = ...
local standard = {
	_G = true, _VERSION = true, assert = true, error = true, getmetatable = true, ipairs = true, next = true,
	pairs = true, pcall = true, rawequal = true, rawget = true, rawlen = true, rawset = true, select = true,
	setmetatable = true, tonumber = true, tostring = true, type = true, warn = true, xpcall = true,
	coroutine = true, math = true, string = true, table = true, utf8 = true, MetatableOf = true, MakeTestContext = true,
}
local names = {}
local function Add(name) names[#names + 1] = name end

-- The members of a usertype object are in its metatable, with sol2's own entries.
local internal = { new = true, class_cast = true, class_check = true }
local function AddMembers(name, object)
	for member in next, MetatableOf(object) do
		if member:sub(1, 2) ~= "__" and not internal[member] then
			Add(name .. "." .. member)
		end
	end
end

local objects = {
	Vec2 = Vec2(), Vec3 = Vec3(), Vec4 = Vec4(), Quat = Quat(), Color = Color(), Mat4 = Mat4(),
	World = world, Random = world.Random, Entity = world:Spawn("Probe"),
}
for name, value in pairs(_G) do
	if not standard[name] then
		Add(name)
		if objects[name] ~= nil then
			AddMembers(name, objects[name])
		elseif type(value) == "table" then
			for member in next, value do
				Add(name .. "." .. member)
			end
		end
	end
end
-- What the Run function of a test receives.
Add("TestContext")
AddMembers("TestContext", MakeTestContext())
-- What a StateMachine object offers.
local machine = StateMachine.New({ Field = "State", Initial = "A", States = { A = {} } })
for member, value in next, getmetatable(machine) do
	if member:sub(1, 2) ~= "__" then
		Add("StateMachine." .. member)
	end
end
return names
)lua";

	// The sandbox hides the metatables of the engine's types from scripts; the walk needs them.
	void BindMetatableOf(ScriptBindingContext& context)
	{
		context.GetLua().set_function("MetatableOf", [](sol::object value, sol::this_state state) {
			value.push(state);
			REQUIRE(lua_getmetatable(state, -1) != 0);
			lua_remove(state, -2);
			return sol::stack::pop<sol::table>(state);
		});
		context.GetLua().set_function("MakeTestContext", [](sol::this_state state) {
			Bindings::PushTestContext(state, nullptr);
			return sol::stack::pop<sol::object>(state);
		});
	}

	// "World:Spawn" and "World.Tick" name the same kind of thing: a member of World.
	std::string Member(std::string name)
	{
		if (const size_t colon = name.find(':'); colon != std::string::npos)
		{
			name[colon] = '.';
		}
		return name;
	}
}

TEST_CASE("Scripting: the ApiRegistry documents exactly the names scripts can reach")
{
	ApiRegistry api;
	RegisterEngineScriptApi(api);
	api.RegisterBinder("Test", &BindMetatableOf);
	ScriptFixture fixture;
	ScriptEngineSpecification specification = fixture.MakeSpecification();
	specification.Api = &api;
	fixture.Create(std::move(specification)).FinishLoading();

	std::set<std::string> reachable;
	for (const std::string& name : Strings(fixture.Eval(Walk)))
	{
		reachable.insert(name);
	}
	// The sandbox's changes to the standard library (the rest of it is Lua's own).
	reachable.insert("math.random");
	reachable.insert("math.randomseed");
	// Types that scripts only meet as values.
	for (const char* type : { "FieldSpec", "DataRow", "ComponentProxy", "StructProxy", "ArrayProxy" })
	{
		reachable.insert(type);
	}

	std::set<std::string> documented;
	for (const ApiEntry* entry : api.GetEntries())
	{
		INFO(entry->Name);
		CHECK_FALSE(entry->Signature.empty());
		CHECK_FALSE(entry->Description.empty());
		CHECK_FALSE(entry->Module.empty());
		documented.insert(Member(entry->Name));
	}

	for (const std::string& name : reachable)
	{
		CHECK_MESSAGE(documented.contains(name), "not documented: ", name);
	}
	for (const std::string& name : documented)
	{
		CHECK_MESSAGE(reachable.contains(name), "documented but not reachable: ", name);
	}
	CHECK(reachable.size() > 150); // the walk saw the API
}
