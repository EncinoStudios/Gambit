#include <doctest/doctest.h>

#include "Scripting/ScriptTestSupport.h"

#include "Gambit/Audio/LuaBindings.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/Bindings/TestContext.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <algorithm>
#include <array>
#include <format>
#include <set>
#include <string>
#include <string_view>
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
	MakeAudioSound = true,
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
	World = world, Random = world.Random, Entity = world:Spawn("Probe"), AudioSound = MakeAudioSound(),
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
		context.GetLua().set_function("MakeAudioSound", [engine = &context.GetEngine()](sol::this_state state) {
			PushAudioSound(state, *engine, 1);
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

	// Tables that scripts write or get; the tests of their keys are with the modules that take them.
	constexpr std::array Written = { "SystemDefinition", "TestDefinition", "StateMachineDefinition", "StateDefinition",
		                             "RayHit",           "PhysicsShape",   "PhysicsQueryOptions" };
	const auto isWritten = [&](std::string_view name) {
		return std::ranges::find(Written, name.substr(0, name.find('.'))) != Written.end();
	};

	std::set<std::string> documented;
	for (const ApiEntry* entry : api.GetEntries())
	{
		INFO(entry->Name);
		CHECK_FALSE(entry->Signature.empty());
		CHECK_FALSE(entry->Description.empty());
		CHECK_FALSE(entry->Module.empty());
		if (!isWritten(entry->Name))
		{
			documented.insert(Member(entry->Name));
		}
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

TEST_CASE("Scripting: the documented keys of the tables that scripts write are the ones the engine takes")
{
	ApiRegistry api;
	RegisterEngineScriptApi(api);
	const auto documentedKeys = [&](std::string_view type) {
		std::set<std::string> keys;
		for (const ApiEntry* entry : api.GetEntries())
		{
			if (entry->Name.starts_with(std::string(type) + "."))
			{
				keys.insert(entry->Name.substr(type.size() + 1));
			}
		}
		return keys;
	};
	// "... (known keys: Run, Scene)" as a set.
	const auto knownKeys = [](const std::string& message) {
		std::set<std::string> keys;
		constexpr std::string_view Prefix = "(known keys: ";
		const size_t start = message.find(Prefix);
		REQUIRE_MESSAGE(start != std::string::npos, message);
		std::string_view rest = std::string_view(message).substr(start + Prefix.size());
		rest = rest.substr(0, rest.find(')'));
		while (!rest.empty())
		{
			const size_t comma = rest.find(", ");
			keys.insert(std::string(rest.substr(0, comma)));
			rest.remove_prefix(comma == std::string_view::npos ? rest.size() : comma + 2);
		}
		return keys;
	};

	ScriptFixture fixture;
	for (const char* function : { "System", "Test" })
	{
		ScriptEngine& engine = fixture.Create();
		const Result<void> loaded =
			engine.LoadScript("Scripts/Main.lua", std::string(function) + "(\"Name\", { Nonsense = 1 })");
		REQUIRE_FALSE(loaded.HasValue());
		CHECK(knownKeys(loaded.GetError().Message) == documentedKeys(std::string(function) + "Definition"));
	}

	CHECK(documentedKeys("StateMachineDefinition") == std::set<std::string>{ "Field", "Initial", "States" });
	CHECK(documentedKeys("StateDefinition") == std::set<std::string>{ "Enter", "Exit", "Update" });
	fixture.Start("");
	CHECK_NOTHROW(static_cast<void>(
		fixture.Eval("local none = function() end return StateMachine.New({ Field = 'State', Initial = 'A', States = { "
	                 "A = { Enter = none, Update = none, Exit = none } } }) ~= nil")));
	CHECK(Contains(
		fixture.EvalError(
			"return StateMachine.New({ Field = 'State', Initial = 'A', States = { A = { Leave = 1 } } })"),
		"Enter, Update and Exit"));
}

TEST_CASE("Scripting: a module adds its own helpers to the test context")
{
	Ref<Bindings::TestRun> run;
	ApiRegistry api;
	RegisterEngineScriptApi(api);
	api.RegisterBinder("Module", [&](ScriptBindingContext& context) {
		using Bindings::ScriptTestContext;
		Bindings::AddTestMethod(
			context, "ExpectEven", [](const ScriptTestContext& self, int64_t value, sol::this_state state) {
				return Bindings::RecordExpectation(self, state, value % 2 == 0, std::format("{} is odd", value));
			});
		Bindings::AddTestMethod(context, "TicksSoFar", [](const ScriptTestContext& self, sol::this_state state) {
			return static_cast<int64_t>(Bindings::RequireTestRun(self, state).Ticks);
		});
		context.GetLua().set_function("MakeTestContext", [&run](sol::this_state state) {
			Bindings::PushTestContext(state, run);
			return sol::stack::pop<sol::object>(state);
		});
	});
	ScriptFixture fixture;
	ScriptEngineSpecification specification = fixture.MakeSpecification();
	specification.Api = &api;
	ScriptEngine& engine = fixture.Create(std::move(specification));
	engine.FinishLoading();
	Bindings::TestRunSettings settings;
	settings.Timeout = 10;
	settings.Step = TimeStep(1.0f / 60.0f);
	settings.MaxWork = 1'000'000'000;
	run = CreateRef<Bindings::TestRun>(engine, *fixture.Scene, settings);

	// The module's helpers work beside the engine's.
	const ScriptValue results =
		fixture.Eval("local t = MakeTestContext() t:Tick(3) return { t:ExpectEven(4), t:ExpectEven(5), t:TicksSoFar(), "
	                 "t:ExpectEq(1, 1) }");
	const ScriptTable* table = results.TryGet<ScriptTable>();
	REQUIRE(table != nullptr);
	REQUIRE(table->size() == 4);
	CHECK(*(*table)[0].Value.TryGet<bool>());
	CHECK_FALSE(*(*table)[1].Value.TryGet<bool>());
	CHECK(Number((*table)[2].Value) == 3.0);
	CHECK(run->Expectations == 3);
	REQUIRE(run->Failures.size() == 1);
	CHECK(run->Failures[0].Message == "5 is odd");
	CHECK(run->Failures[0].Line == 1);

	run->Engine = nullptr;
	run->Scene = nullptr;
	CHECK(Contains(fixture.EvalError("return MakeTestContext():TicksSoFar()"), "the test has finished"));
}
