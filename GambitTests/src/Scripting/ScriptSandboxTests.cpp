#include <doctest/doctest.h>

#include "Scripting/ScriptTestSupport.h"
#include "TestUtils/ProcessLocale.h"

#include "Gambit/Scripting/LuaBindings.h"

#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What scripts must not be able to do (D-064): run for longer than their budget in a single call from the engine, use
// more memory than their limit, end the process, change the engine's types, or see something that differs between runs.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	struct Attack
	{
		const char* Name;
		const char* Code;
	};

	// The budgets are small enough for a debug build and the default memory limit is far away.
	ScriptEngine& CreateWithBudget(ScriptFixture& fixture, uint64_t instructions)
	{
		ScriptEngineSpecification specification = fixture.MakeSpecification();
		specification.Limits.InstructionsPerCall = instructions;
		return fixture.Create(std::move(specification));
	}
}

TEST_CASE("Scripting: the watchdog counts the work of library functions that loop in C" * doctest::test_suite("slow"))
{
	// Each of these ran for hours, or forever, within a few VM instructions.
	constexpr std::array Attacks = {
		Attack{ "string.rep of nothing", "string.rep('', 1 << 62)" },
		Attack{ "string.rep with an empty separator", "string.rep('', 1 << 62, '')" },
		Attack{ "table.move", "table.move({}, 1, 1 << 62, 1)" },
		Attack{ "table.concat",
		        "table.concat(setmetatable({}, { __index = function() return '' end }), '', 1, 1 << 62)" },
		Attack{ "table.insert", "table.insert(setmetatable({}, { __len = function() return 1 << 62 end }), 1, 1)" },
		Attack{ "table.remove", "table.remove(setmetatable({}, { __len = function() return 1 << 62 end }), 1)" },
		Attack{
			"table.sort",
			"table.sort(setmetatable({}, { __len = function() return 2^31 - 2 end, __index = function() return 1 end, "
			"__newindex = function() end }))" },
		Attack{ "a pattern that backtracks",
		        "string.find(string.rep('a', 40), string.rep('a?', 40) .. string.rep('a', 41))" },
		Attack{ "a pattern with many wildcards", "string.find(string.rep('a', 5000), '.-.-.-.-b')" },
		Attack{ "a pattern with a capture", "string.find(string.rep('a', 100000), '(.*)b%1')" },
		Attack{ "a balanced pattern", "string.gsub(string.rep('(', 100000), '%b()', '')" },
		Attack{ "a pattern with a long set",
		        "string.find(string.rep('b', 10000), '[' .. string.rep('a', 10000) .. ']')" },
		Attack{ "a plain search", "string.find(string.rep('a', 100000), string.rep('a', 50000) .. 'b', 1, true)" },
		Attack{ "converting long strings", "local s = string.rep(' ', 1e6) while true do local _ = tonumber(s) end" },
		Attack{ "comparing long strings",
		        "local a, b = string.rep('x', 1e6), string.rep('x', 1e6) while true do local _ = a == b end" },
		Attack{ "ordering long strings",
		        "local a, b = string.rep('x', 1e6), string.rep('x', 1e6) while true do local _ = a < b end" },
		Attack{ "counting characters", "local s = string.rep('x', 1e6) while true do utf8.len(s) end" },
		Attack{ "compiling", "local s = '--' .. string.rep('x', 1e6) while true do load(s) end" },
		Attack{ "copying strings", "local s = string.rep('x', 1e6) while true do local _ = s .. 'y' end" },
		Attack{ "unpacking", "while true do pcall(table.unpack, {}, 1, 900000) end" },
		Attack{ "formatting numbers", "while true do string.format('%99.99f', 1e308) end" },
		Attack{ "looking up long names",
		        "local v, s = Vec3(), string.rep('x', 1e6) while true do pcall(function() return v[s] end) end" },
		Attack{ "misspelling members", "local v = Vec3() while true do pcall(function() return v.Normalised end) end" },
		Attack{ "wrong arguments", "local v = Vec3() while true do pcall(v.Dot, v, 1) end" },
		Attack{ "an enum of many names", "local names = {} for i = 1, 5000 do names[i] = 'N' .. i end Enum(names)" },
		Attack{ "a component of many fields",
		        "local fields = {} for i = 1, 5000 do fields['F' .. i] = 0.0 end Component('Wide', fields)" },
	};
	for (const Attack& attack : Attacks)
	{
		INFO(attack.Name);
		ScriptFixture fixture;
		CreateWithBudget(fixture, 2'000'000);
		const std::string message = fixture.EvalError(attack.Code);
		CHECK_MESSAGE(Contains(message, "instruction limit of 2000000 exceeded"), message);
		// The next call has its budget again.
		CHECK(fixture.Eval("return 1 + 1") == ScriptValue(int64_t{ 2 }));
	}
}

TEST_CASE("Scripting: handlers cannot keep a script running after its budget is spent")
{
	constexpr std::array Attacks = {
		Attack{ "a message handler that loops", "local function loop() while true do end end xpcall(loop, loop)" },
		Attack{ "a to-be-closed variable that loops",
		        "local function f() local x <close> = setmetatable({}, { __close = function() while true do end end }) "
		        "error('a') end while true do pcall(f) end" },
		Attack{ "a to-be-closed variable of a coroutine",
		        "local loop = function() while true do end end local co = coroutine.wrap(function() "
		        "local x <close> = setmetatable({}, { __close = loop }) loop() end) co()" },
		Attack{ "catching in a loop", "while true do pcall(function() while true do end end) end" },
		Attack{ "raising in a loop", "while true do pcall(error) end" },
		Attack{ "raising in a binding", "local v = Vec3() while true do pcall(v.Dot) end" },
		Attack{
			"yielding",
			"local co = coroutine.wrap(function() while true do coroutine.yield() end end) while true do co() end" },
		Attack{ "an error object that loops",
		        "error(setmetatable({}, { __tostring = function() while true do end end }))" },
	};
	for (const Attack& attack : Attacks)
	{
		INFO(attack.Name);
		ScriptFixture fixture;
		CreateWithBudget(fixture, 200'000);
		const std::string message = fixture.EvalError(attack.Code);
		CHECK_MESSAGE(Contains(message, "instruction limit of 200000 exceeded"), message);
		CHECK(fixture.Eval("return 1 + 1") == ScriptValue(int64_t{ 2 }));
	}
}

TEST_CASE("Scripting: the watchdog counts the work of the engine's functions" * doctest::test_suite("slow"))
{
	constexpr std::array Attacks = {
		Attack{ "Spawn", "while true do world:Spawn('X') end" },
		Attack{ "Count", "while true do world:Count('Transform') end" },
		Attack{ "Find", "while true do world:Find('Nobody') end" },
		Attack{ "SetEnabled", "while true do root:SetEnabled(not root:IsEnabled()) end" },
		Attack{ "WorldPosition", "while true do local _ = leaf:WorldPosition() end" },
		Attack{ "SetParent", "while true do leaf:SetParent(nil) leaf:SetParent(root) end" },
		Attack{ "Emit", "while true do world:Emit('E', { A = 1 }) end" },
		Attack{ "print", "while true do print('x') end" },
		Attack{ "Debug", "while true do Debug.DrawLine(Vec3(), Vec3()) end" },
	};
	for (const Attack& attack : Attacks)
	{
		INFO(attack.Name);
		ScriptFixture fixture;
		CreateWithBudget(fixture, 300'000);
		const std::string message = fixture.EvalError(
			"local world = ... local root = world:Spawn('Root', { Transform = {} }) local leaf = root "
			"for i = 1, 100 do local child = world:Spawn('C', { Transform = {} }) child:SetParent(leaf) leaf = child "
			"end "
			+ std::string(attack.Code));
		CHECK_MESSAGE(Contains(message, "instruction limit of 300000 exceeded"), message);
		CHECK(fixture.Scene->GetEntityCount() < 2000);
	}
}

TEST_CASE(
	"Scripting: a payload that refers to a table many times is not copied without bound" * doctest::test_suite("slow"))
{
	ScriptFixture fixture;
	fixture.Create();
	// 60 tables that stand for 10^15 values.
	const std::string message = fixture.EvalError(R"lua(
local world = ...
local value = 1
for level = 1, 7 do
	local list = {}
	for i = 1, 100 do list[i] = value end
	value = list
end
world:Emit("Big", { Value = value })
)lua");
	CHECK_MESSAGE(Contains(message, "the payload is not plain data: more than"), message);
	CHECK(Contains(
		fixture.EvalError(R"lua(
local text, list = string.rep("x", 1 << 20), {}
for i = 1, 100 do list[i] = text end
(...):Emit("Big", { Value = list })
)lua"),
		"bytes of strings"));
}

// D-064: sol2 takes registry references in noexcept functions, so a memory error there would end the process. This
// declares far more functions than any fixed reserve would hold, with the memory limit reached in every place.
TEST_CASE(
	"Scripting: the engine holds any number of references when a script is out of memory" * doctest::test_suite("slow"))
{
	ScriptFixture fixture;
	ScriptEngineSpecification specification = fixture.MakeSpecification();
	specification.Limits.MemoryBytes = size_t{ 6 } << 20;
	specification.Limits.InstructionsPerCall = 1'000'000'000; // the full collections near the limit are work too
	ScriptEngine& engine = fixture.Create(std::move(specification));
	const Result<void> loaded = engine.LoadScript("Scripts/Main.lua", R"lua(
local i = 0
while true do
	i = i + 1
	System("System" .. i, { OnCreate = function() return i end, OnUpdate = function() return i end,
		OnDestroy = function() return i end })
end
)lua");
	REQUIRE_FALSE(loaded.HasValue());
	CHECK_MESSAGE(Contains(loaded.GetError().Message, "ran out of memory"), loaded.GetError().Message);
	CHECK(engine.GetSystems().size() * 3 > 4096);
	CHECK(fixture.Eval("return 1 + 1") == ScriptValue(int64_t{ 2 }));
}

TEST_CASE("Scripting: a script that keeps spawning gets an error when the world is full")
{
	ScriptFixture fixture;
	fixture.Create();
	fixture.Scene->SetEntityLimit(100);
	CHECK(Contains(
		fixture.EvalError("while true do (...):Spawn('Leak') end"), "World:Spawn: the world is full (100 entities)"));
	CHECK(fixture.Scene->GetEntityCount() == 100);
}

TEST_CASE("Scripting: queries that a script keeps count against its memory")
{
	ScriptFixture fixture;
	ScriptEngineSpecification specification = fixture.MakeSpecification();
	specification.Limits.MemoryBytes = size_t{ 4 } << 20;
	fixture.Create(std::move(specification));
	for (int index = 0; index < 5000; ++index)
	{
		fixture.Scene->CreateEntity("E").AddComponent<HealthComponent>();
	}
	// Each holds the UUIDs of 5000 entities; ones that nothing refers to are collected in time.
	CHECK(
		fixture.Eval("local n = 0 for i = 1, 500 do for e in (...):Query('Health') do n = n + 1 break end end return n")
		== ScriptValue(int64_t{ 500 }));
	CHECK(Contains(
		fixture.EvalError("local kept = {} while true do kept[#kept + 1] = (...):Query('Health') end"),
		"ran out of memory"));
}

TEST_CASE("Scripting: scripts cannot reach or change the insides of the engine's types")
{
	ScriptFixture fixture;
	fixture.Start("");

	// sol2 finds the metamethods of a type as members: destroying a value twice was a use after free. No documented
	// type gives them away; MissingMemberTests.cpp destroys objects of a type that nothing documents.
	for (const char* code :
	     { "Vec3(1, 2, 3).__gc(Vec3())", "return Vec3.__gc", "return (...).__gc", "return (...).Random.__gc",
	       "(...):Spawn('A', { Transform = {} }):Get('Transform').Translation:__gc()",
	       "(...):Spawn('A', { Transform = {} }):Get('Transform'):__gc()", "return (...):Spawn('A').__index",
	       "return (...):Spawn('A').__newindex" })
	{
		INFO(code);
		const std::string error = fixture.EvalError(code);
		CHECK_MESSAGE(
			(Contains(error, "has no member '__") || Contains(error, "Transform has no field '__gc'")), error);
	}

	for (const char* code :
	     { "Vec3.Dot = function() end", "Vec3[Vec2()] = 1", "Vec3.__index = nil", "Entity.Destroy = nil" })
	{
		INFO(code);
		CHECK(Contains(fixture.EvalError(code), "the engine's types cannot be changed"));
	}
	CHECK(fixture.Eval("return getmetatable(Vec3())") == ScriptValue(false));
	CHECK(fixture.Eval("return getmetatable(Vec3)") == ScriptValue(false));
	CHECK(fixture.Eval("return getmetatable(...)") == ScriptValue(false));
}

TEST_CASE("Scripting: scripts cannot remove what sol2 keeps for the types")
{
	ScriptFixture fixture;
	ScriptEngine& engine = fixture.Create();
	// Before the globals are frozen a script may change them, and this one takes everything it can find.
	REQUIRE(engine
	            .LoadScript("Scripts/Main.lua", R"lua(
local next, assert, G, names = next, assert, _G, {}
for key in next, G do names[#names + 1] = key end
for _, key in ipairs(names) do
	assert(key:sub(1, 4) ~= "sol.", key)
	G[key] = nil
end
)lua")
	            .HasValue());
	engine.FinishLoading();
	const Result<ScriptValue> value =
		engine.Evaluate("local world = ... return world:Spawn('A', { Transform = {} }).Name");
	REQUIRE(value.HasValue());
	CHECK(*value == ScriptValue(std::string("A")));
}

TEST_CASE("Scripting: nothing that scripts see depends on addresses or on the garbage collector")
{
	const auto run = [](bool shifted) {
		// Other blocks on the heap: the objects get other addresses, in another order.
		std::vector<Scope<std::vector<char>>> blocks;
		for (size_t index = 0; shifted && index < 20'000; ++index)
		{
			blocks.push_back(CreateScope<std::vector<char>>(16 + index * 7919 % 256));
		}
		for (size_t index = 0; index < blocks.size(); index += 2 + index % 3)
		{
			blocks[index] = nullptr;
		}
		ScriptFixture fixture;
		fixture.Create();
		return fixture.Eval(R"lua(
local result = {}
local function Add(value) result[#result + 1] = tostring(value) end
Add({}) Add(print) Add(function() end) Add(coroutine.create(print))
-- The order of keys that are objects comes from their creation, not from their addresses.
local keys, set = {}, {}
for i = 1, 200 do
	keys[i] = i % 3 == 0 and {} or i % 3 == 1 and function() return i end or Vec3(i, 0, 0)
	set[keys[i]] = i
end
for _, index in pairs(set) do Add(index) end
return result
)lua");
	};
	const ScriptValue first = run(false);
	CHECK(first == run(true));
	const std::vector<std::string> lines = Strings(first);
	REQUIRE(lines.size() == 204);
	for (size_t index = 0; index < 4; ++index)
	{
		CHECK_MESSAGE(Contains(lines[index], "(address hidden)"), lines[index]);
	}

	ScriptFixture fixture;
	fixture.Create();
	CHECK(Contains(fixture.EvalError("return string.format('%p', {})"), "'%p'"));
	// Setting the mode of a metatable that is in use already does not make the table weak.
	CHECK(
		fixture.Eval("local meta = {} local weak = setmetatable({}, meta) meta.__mode = 'kv' "
	                 "for i = 1, 100 do weak[{}] = {} end for i = 1, 20000 do local _ = { i } end "
	                 "local n = 0 for _ in pairs(weak) do n = n + 1 end return n")
		== ScriptValue(int64_t{ 100 }));
}

// Lua keeps the strings that the API gets as C strings in a small cache. Keyed by their addresses, it created a varying
// number of string objects, and with it varying hashes for the objects created later.
TEST_CASE("Scripting: the objects that Lua creates do not depend on the addresses of C strings")
{
	const auto run = [](bool sameAddress) {
		ScriptFixture fixture;
		lua_State* lua = fixture.Create().GetLuaState();
		const std::string text = "a string that is too long for the table of interned strings of Lua";
		std::vector<std::string> copies(64, text);
		for (const std::string& copy : copies)
		{
			lua_pushstring(lua, sameAddress ? copies.front().c_str() : copy.c_str());
			lua_pop(lua, 1);
		}
		const size_t used = fixture.Engine->GetMemoryUsage();
		const std::vector<std::string> order =
			Strings(fixture.Eval("local set, order = {}, {} for i = 1, 50 do set[{}] = i end "
		                         "for _, index in pairs(set) do order[#order + 1] = tostring(index) end return order"));
		REQUIRE(order.size() == 50);
		return std::pair(used, order);
	};
	CHECK(run(true) == run(false));
}

TEST_CASE("Scripting: require and declarations work inside coroutines")
{
	ScriptFixture fixture;
	fixture.Write("Scripts/Util.lua", "return { Value = 42 }");
	fixture.Start(R"lua(
Component("Seen", { Value = Int(0) })
coroutine.wrap(function()
	local util = require("Util")
	System("InCoroutine", {
		OnUpdate = function(world) world:Spawn("Seen", { Seen = { Value = util.Value } }) end,
	})
	Test("AlsoInCoroutine", { Run = function() end })
end)()
for i = 1, 20000 do local _ = { i } end -- the collector takes the coroutine
)lua");
	fixture.Tick(2);
	CHECK(fixture.Engine->GetErrors().empty());
	CHECK(fixture.Engine->GetTests().size() == 1);
	CHECK(fixture.Eval("return (...):Count('Seen')") == ScriptValue(int64_t{ 2 }));
	CHECK(fixture.Eval("local _, seen = (...):QueryFirst('Seen') return seen.Value") == ScriptValue(int64_t{ 42 }));
}

TEST_CASE("Scripting: values of different types are not equal")
{
	ScriptFixture fixture;
	fixture.Start("");
	CHECK(
		fixture.Eval("local world = ... local e = world:Spawn('A', { Transform = {} }) "
	                 "return { Vec3() == Vec2(), Vec3() == e, e == e:Get('Transform'), Quat() == Vec4(), Vec3() == "
	                 "Vec3(), e == e }")
		== fixture.Eval("return { false, false, false, false, true, true }"));
}

TEST_CASE("Scripting: long error messages are cut")
{
	ScriptFixture fixture;
	fixture.Create();
	const std::string message = fixture.EvalError("error(string.rep('e', 1000000))");
	CHECK(message.size() < 10000);
	CHECK(Contains(message, "bytes)"));
	CHECK(Contains(fixture.EvalError("error()"), "(an error object of type nil)"));
	CHECK(Contains(
		fixture.EvalError("error(setmetatable({}, { __tostring = function() return 5 end }))"),
		"(an error object of type table)"));
	CHECK(Contains(
		fixture.EvalError("error(setmetatable({}, { __tostring = function() error('inside') end }))"), "inside"));
}

TEST_CASE("Scripting: recursion through the engine's functions is an error" * doctest::test_suite("slow"))
{
	constexpr std::array Attacks = {
		Attack{ "a script function", "local function f(n) return 1 + f(n + 1) end return f(1)" },
		Attack{
			"__index",
			"local t = setmetatable({}, {}) getmetatable(t).__index = function(t, k) return t[k + 1] end return t[1]" },
		Attack{ "table.sort", "local function f(a, b) table.sort({ 3, 2, 1 }, f) return a < b end return f(1, 2)" },
		Attack{ "string.gsub", "local function f() return (string.gsub('a', 'a', f)) end return f()" },
		Attack{ "__tostring",
		        "local mt = {} mt.__tostring = function() return tostring(setmetatable({}, mt)) end "
		        "return tostring(setmetatable({}, mt))" },
		Attack{ "print",
		        "local mt = {} mt.__tostring = function() print(setmetatable({}, mt)) return '' end "
		        "print(setmetatable({}, mt))" },
	};
	for (const Attack& attack : Attacks)
	{
		INFO(attack.Name);
		ScriptFixture fixture;
		fixture.Create();
		CHECK(Contains(fixture.EvalError(attack.Code), "overflow"));
		CHECK(fixture.Eval("return 1 + 1") == ScriptValue(int64_t{ 2 }));
	}
}

TEST_CASE("Scripting: the locale of the process does not reach scripts")
{
	ScriptFixture fixture;
	fixture.Create();
	const auto evaluate = [&] {
		return Strings(fixture.Eval(R"lua(
local text = 1.5 .. "|" .. string.format("%.2f", 0.25) .. "|" .. tostring(tonumber("2.5")) .. "|"
	.. tostring(tonumber("2,5")) .. "|" .. tostring(("\xE4"):match("%a")) .. "|" .. ("\xE4"):upper():byte()
return { text, tostring("Z" < "a"), tostring(0 / 0), string.format("%f %g", 0 / 0, -(0 / 0)) }
)lua"));
	};
	const std::vector<std::string> expected = { "1.5|0.25|2.5|nil|nil|228", "true", "nan", "nan nan" };
	CHECK(evaluate() == expected);
	const ProcessLocale german("de_DE.ISO-8859-1", "de_DE.ISO8859-1", "de_DE.UTF-8", "de-DE");
	if (!german.IsSet())
	{
		MESSAGE("skipped: this machine has no German locale");
		return;
	}
	CHECK(evaluate() == expected);
}

TEST_CASE("Scripting: an object of the engine is not taken for a table")
{
	ScriptFixture fixture;
	fixture.Create();
	for (const char* code : { "Enum(Vec3())", "Component('X', Vec3())", "System('X', Vec3())", "Test('X', ...)",
	                          "Component('X', { A = Array(Vec3()) })", "Component('X', { A = Array(Int, Vec3()) })",
	                          "(...):Spawn(Vec3())", "(...):Spawn('X', ...)", "(...):Spawn('X', { Health = Vec3() })",
	                          "(...):Emit('X', ...)", "SortedPairs(Vec3())", "Table.Copy(Vec3())" })
	{
		INFO(code);
		CHECK_FALSE(fixture.EvalError(code).empty());
	}
}
