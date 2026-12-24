#include "Scripting/ApiTestSupport.h"
#include "TestSupport.h"

#include <map>
#include <set>
#include <vector>

// D-137: reading or calling a member that an engine type or an engine table does not have is an error in the script's
// language. The first test walks the ApiRegistry, so that a new type or table is held to it without a line here.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// The documented types that are tables which scripts write: a key they do not have is reported where they are used.
	bool IsWrittenTable(std::string_view name)
	{
		return name.ends_with("Definition") || name == "PhysicsShape" || name == "PhysicsQueryOptions";
	}

	// Types without members of their own: their keys are fields, or elements.
	bool AnswersItself(std::string_view name)
	{
		return name == "ComponentProxy" || name == "StructProxy" || name == "ArrayProxy" || name == "DataRow";
	}

	// The error of `code`, without the location of the only line.
	std::string ErrorOf(ScriptFixture& fixture, std::string_view code)
	{
		const std::string message = fixture.EvalError(code);
		constexpr std::string_view Location = "(evaluate):1: ";
		const size_t found = message.find(Location);
		REQUIRE_MESSAGE(found != std::string::npos, message);
		return message.substr(found + Location.size());
	}
}

TEST_CASE("Scripting: every type and table of the API refuses the members that it does not have")
{
	ApiFixture api;
	std::map<std::string, std::vector<std::string>> members;
	std::set<std::string> globals;
	std::set<std::string> types;
	for (const ApiEntry* entry : api.Registry.GetEntries())
	{
		const size_t separator = entry->Name.find_first_of(".:");
		if (separator != std::string::npos)
		{
			members[entry->Name.substr(0, separator)].push_back(entry->Name.substr(separator + 1));
		}
		else if (entry->Kind == ApiEntryKind::Table || entry->Kind == ApiEntryKind::Constant)
		{
			globals.insert(entry->Name);
		}
		else if (entry->Kind == ApiEntryKind::Type && !IsWrittenTable(entry->Name))
		{
			types.insert(entry->Name);
		}
	}
	const auto refuses = [&](const std::string& expression, const std::string& owner, std::string_view kind) {
		const std::string error = api.Error(std::format("local value = {}.Nonsense", expression));
		const std::string wanted = std::format(":12: {} has no {} 'Nonsense'", owner, kind);
		CHECK_MESSAGE(Contains(error, wanted), expression, ": ", error);
		CHECK_MESSAGE(Contains(api.Error(std::format("{}:Nonsense(1)", expression)), wanted), expression);
		CHECK_MESSAGE(
			Contains(api.Error(std::format("local value = {}[1]", expression)), "are named by strings"), expression);
	};

	for (const std::string& name : globals)
	{
		INFO(name);
		const bool constants = name == "Key" || name == "MouseButton" || name.starts_with("Gamepad");
		refuses(name, name, constants ? "constant" : "member");
	}
	CHECK(globals.size() == 14);
	size_t objects = 0;
	for (const std::string& name : types)
	{
		INFO(name);
		if (AnswersItself(name) || name == "RayHit" || name == "FieldSpec") // the last two: see below
		{
			continue;
		}
		if (name != "TestContext")
		{
			refuses(name, name, "member"); // Vec3.Nonsense
		}
		refuses("objects." + name, name, "member");
		++objects;
		// What is documented is there.
		for (const std::string& member : members[name])
		{
			const std::string error = api.Error(std::format("local value = objects.{}.{}", name, member));
			CHECK_MESSAGE(error.empty(), error);
		}
	}
	CHECK(objects == 11);
	refuses("objects.StateMachine", "StateMachine", "member");
}

TEST_CASE("Scripting: a field declaration refuses the members that it does not have")
{
	ScriptFixture fixture;
	ScriptEngine& engine = fixture.Create();
	const ScopedLogCapture capture;
	const Result<void> loaded = engine.LoadScript("Scripts/Main.lua", "local spec = Int(1)\nspec:Range(0, 5)");
	REQUIRE_FALSE(loaded);
	CHECK_MESSAGE(
		Contains(loaded.GetError().Message, "Scripts/Main.lua:2: FieldSpec has no member 'Range'"),
		loaded.GetError().Message);
}

TEST_CASE("Scripting: the error for a missing member helps")
{
	ScriptFixture fixture;
	fixture.Start("");
	const auto check = [&](std::string_view code, std::string_view expected) {
		CHECK(
			ErrorOf(
				fixture, std::format("local world = ... local e = world:Spawn('A', {{ Transform = {{}} }}) {}", code))
			== expected);
	};

	// The three calls and reads that answered nil, or "attempt to call a nil value".
	check(
		"return e.Transform", "Entity has no member 'Transform' (a component is read with entity:Get(\"Transform\"))");
	check("return Vec3.Normalized", "Vec3 has no member 'Normalized' (did you mean 'Normalize'?)");
	check("e:Step(1)", "Entity has no member 'Step' (its components are read with entity:Get)");
	// Close names, whatever their case; far ones are not guessed at.
	check("return e.isvalid", "Entity has no member 'isvalid' (did you mean 'IsValid'?)");
	check("return Vec3(1, 2, 3).X", "Vec3 has no member 'X' (did you mean 'x'?)");
	check("return Vec3(1, 2, 3):Lenght()", "Vec3 has no member 'Lenght' (did you mean 'Length'?)");
	// Every other letter is one change from "x": none is a guess.
	check("return Vec3(1, 2, 3).w", "Vec3 has no member 'w'");
	check("return world:FindEntity('A')", "World has no member 'FindEntity' (did you mean 'Find'?)");
	check("return Math.Smoothstep(0, 1, 0.5)", "Math has no member 'Smoothstep' (did you mean 'SmoothStep'?)");
	check("return Math.Banana", "Math has no member 'Banana'");
	check("return Key.space", "Key has no constant 'space' (did you mean 'Space'?)");
	check("return Key.Banana", "Key has no constant 'Banana'");
	check("return Key[1]", "Key: its constants are named by strings");
	check("return Vec3.new(1, 2, 3)", "Vec3 has no member 'new'");
	// A property belongs to the objects of a type.
	check("return Vec3.x", "Vec3.x is a property of an object, not of the type Vec3");
	// Other keys, long ones and ones with zeros.
	check("return Vec3()[1]", "Vec3: its members are named by strings, got a number");
	check("return e[nil]", "Entity: its members are named by strings, got nil");
	check("return e[Vec2()]", "Entity: its members are named by strings, got a Vec2");
	check(
		"return e[('x'):rep(1000)]",
		std::format("Entity has no member '{}...' (its components are read with entity:Get)", std::string(64, 'x')));
	// The metamethods and what the binding library keeps with them are no members.
	for (const char* name : { "__index", "__gc", "__name", "class_cast", "class_check" })
	{
		check(std::format("return Vec3().{}", name), std::format("Vec3 has no member '{}'", name));
		check(std::format("return Mat4().{}", name), std::format("Mat4 has no member '{}'", name));
	}
}

TEST_CASE("Scripting: a script can go on after a missing member, and its own tables stay Lua's")
{
	ScriptFixture fixture;
	fixture.Start("");
	CHECK(
		Strings(fixture.Eval(R"lua(
local e = (...):Spawn("A", { Transform = {} })
local results = {}
local function Add(...) results[#results + 1] = table.concat({ ... }, " ") end
local ok, message = pcall(function() return e.Transform.Translation end)
Add(tostring(ok), message:match("Entity has no member") or message)
-- rawget and iterating find what there is, without errors.
Add(tostring(rawget(Physics, "Banana")), type(rawget(Physics, "Raycast")))
local count = 0
for _ in pairs(Math) do count = count + 1 end
Add(tostring(count == 9), tostring(next({}) == nil), tostring(getmetatable(Math)))
-- A table of the script, a string and the libraries of Lua.
Add(tostring(({}).Banana), tostring(("x").Banana), tostring(string.Banana), tostring(math.Banana))
Add(tostring(setmetatable({}, { __index = Math }).Pi == Math.Pi))
-- A copy of an engine table is a plain table.
local copy = Table.Copy(Math)
Add(tostring(copy.Banana), tostring(copy.Pi == Math.Pi), tostring(getmetatable(copy)))
return results
)lua"))
		== std::vector<std::string>{ "false Entity has no member", "nil function", "true true false", "nil nil nil nil",
	                                 "true", "nil true nil" });
	// The globals of a script and the fields of a component are not touched by this.
	CHECK(fixture.Eval("return Banana") == ScriptValue());
	CHECK(Contains(fixture.EvalError("return (...):Spawn('A', { Transform = {} }):Get('Transform').Banana"), "Banana"));
}

TEST_CASE("Scripting: what Physics finds refuses keys that it does not have")
{
	ApiFixture api;
	World& world = *api.Fixture.Scene;
	const auto run = [&](std::string_view code) { return api.Error(code); };
	REQUIRE(run("world:Spawn('Floor', { Transform = {}, BoxCollider = {} })").empty());
	world.Tick(TimeStep(1.0f / 60.0f));
	const std::string hit = "local hit = Physics.Raycast(Vec3(0, 5, 0), Vec3(0, -1, 0)) assert(hit ~= nil) ";
	CHECK(Contains(run(hit + "local value = hit.Position"), ":12: RayHit has no member 'Position'"));
	CHECK(Contains(run(hit + "local value = hit.normal"), "RayHit has no member 'normal' (did you mean 'Normal'?)"));
	// Otherwise it is the table that it was: scripts can add to it, compare it and walk it.
	CHECK(
		run(hit + "hit.Mine = 1 assert(hit.Mine == 1) local n = 0 for _ in pairs(hit) do n = n + 1 end assert(n == 6)")
			.empty());
	CHECK(run(hit
	          + "local other = Physics.Raycast(Vec3(0, 5, 0), Vec3(0, -1, 0)) local t = objects.TestContext "
	            "t:ExpectEq(hit, other) t:ExpectEq(rawequal(hit, other), false) "
	            "t:ExpectEq(hit, { Entity = hit.Entity, Point = hit.Point, Normal = hit.Normal, "
	            "Distance = hit.Distance, Fraction = hit.Fraction })")
	          .empty());
	REQUIRE(api.Run != nullptr);
	CHECK(api.Run->Expectations == 3);
	CHECK(api.Run->Failures.empty());
}

TEST_CASE("Scripting: a member that a module forgot to document is there, and an unknown type's insides are safe")
{
	struct Probe
	{
		int Value = 7;
	};
	ApiRegistry api;
	RegisterEngineScriptApi(api);
	api.RegisterBinder("Module", [](ScriptBindingContext& context) {
		context.NewType<Probe>(
			"Probe", sol::call_constructor, sol::factories([] { return Probe{}; }), "Value",
			sol::property([](const Probe& self) { return self.Value; }), "Twice",
			[](const Probe& self) { return self.Value * 2; });
	});
	ScriptFixture fixture;
	ScriptEngineSpecification specification = fixture.MakeSpecification();
	specification.Api = &api;
	fixture.Create(std::move(specification)).FinishLoading();
	CHECK(fixture.Eval("return Probe().Value + Probe():Twice()") == ScriptValue(int64_t{ 21 }));
	CHECK(fixture.Eval("return Probe().Nonsense") == ScriptValue()); // nothing says what it has
	// The binding library finds its metamethods as members: destroying an object twice was a use after free.
	CHECK(
		fixture.Eval("local p = Probe() local destroy = p.__gc destroy(p) destroy(p) "
	                 "return { pcall(function() return p.Value end), Probe().Value }")
		!= ScriptValue());
	CHECK(fixture.Eval("local p, v = Probe(), Vec3(1, 2, 3) p.__gc(v) return v.y") == ScriptValue(2.0));
}
