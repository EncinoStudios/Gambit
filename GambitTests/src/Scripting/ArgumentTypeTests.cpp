#include "Scripting/ApiTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/ApiSignature.h"
#include "Gambit/Scripting/Bindings/ArgumentTypes.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <string_view>
#include <vector>

// D-133: an argument of a wrong type and a missing one are reported in the words of the documentation. The test walks
// the whole ApiRegistry, so that a new function is held to it without a line here; a signature that is wrong about what
// a function takes fails it too.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// What a signature names, as a Lua expression that has that type. Empty: the test does not know the type.
	std::string Sample(std::string_view type)
	{
		if (type.ends_with('?'))
		{
			type.remove_suffix(1);
		}
		if (type == "number" || type == "integer" || type == "any")
		{
			return "1";
		}
		if (type == "string")
		{
			return "'x'";
		}
		if (type.starts_with('"'))
		{
			return std::string(type);
		}
		if (type == "boolean")
		{
			return "true";
		}
		if (type == "ComponentName")
		{
			return "'Transform'";
		}
		if (type == "function" || type.starts_with("fun("))
		{
			return "function() end";
		}
		for (const std::string_view name : { "Vec2", "Vec3", "Vec4", "Quat", "Color", "Mat4" })
		{
			if (type == name)
			{
				return std::string(name) + "()";
			}
		}
		for (const std::string_view name : { "Key.A", "MouseButton.Left", "GamepadButton.A", "GamepadAxis.LeftX" })
		{
			if (name.substr(0, name.find('.')) == type)
			{
				return std::string(name);
			}
		}
		for (const std::string_view name : { "Entity", "World", "Random", "FieldSpec", "TestContext", "StateMachine" })
		{
			if (type == name)
			{
				return "objects." + std::string(name);
			}
		}
		if (type == "Component")
		{
			return "objects.Component";
		}
		if (type == "PhysicsShape")
		{
			return "{ Type = 'Sphere', Radius = 1 }";
		}
		for (const std::string_view name : { "SystemDefinition", "TestDefinition", "StateMachineDefinition",
		                                     "StateDefinition", "PhysicsQueryOptions" })
		{
			if (type == name)
			{
				return "{}";
			}
		}
		if (type == "table" || type.starts_with('{') || type.starts_with("table<") || type.ends_with("[]"))
		{
			return "{}";
		}
		return {};
	}

	// A value of every kind, by the names that signatures use.
	constexpr std::array<std::pair<std::string_view, std::string_view>, 17> Wrong = { {
		{ "boolean", "true" },
		{ "string", "'wrong'" },
		{ "number", "7.5" },
		{ "integer", "3" },
		{ "table", "{ 1, 2, 3 }" },
		{ "function", "print" },
		{ "thread", "coroutine.create(print)" },
		{ "Mat4", "Mat4()" },
		{ "Vec2", "Vec2()" },
		{ "Vec3", "Vec3()" },
		{ "Quat", "Quat()" },
		{ "Color", "Color()" },
		{ "Entity", "entity" },
		{ "World", "world" },
		{ "Random", "world.Random" },
		{ "ComponentProxy", "proxy" },
		{ "Vec4", "Vec4()" },
	} };

	// Whether a parameter of this type takes a value of the type `given` (a name of Wrong).
	bool Takes(std::string_view type, std::string_view given)
	{
		for (std::string_view member : Bindings::SplitArgumentType(type))
		{
			if (member.ends_with('?'))
			{
				member.remove_suffix(1);
			}
			const bool text = member == "string" || member == "ComponentName" || member.starts_with('"');
			const bool table = Sample(member).starts_with('{');
			const bool function = member == "function" || member.starts_with("fun(");
			const bool constant = member == "Key" || member == "MouseButton" || member.starts_with("Gamepad");
			const bool component = member == "Component" && (given == "table" || given == "ComponentProxy");
			if (member == "any" || member == given || component || (given == "string" && text)
			    || (given == "integer" && (member == "number" || constant)) || (given == "table" && table)
			    || (given == "function" && function))
			{
				return true;
			}
		}
		return false;
	}

	bool IsCallable(const ApiEntry& entry)
	{
		return entry.Kind == ApiEntryKind::Function || entry.Kind == ApiEntryKind::Method
			|| (entry.Kind == ApiEntryKind::Type && ParseApiSignature(entry).Callable);
	}

	// "objects.World.Spawn(objects.World, a, b)", "Math.Clamp(a, b)", "Vec3(a, b)".
	std::string Call(const ApiEntry& entry, const std::vector<std::string>& arguments)
	{
		std::string function = entry.Name;
		std::string list;
		if (entry.Kind == ApiEntryKind::Method)
		{
			const size_t colon = entry.Name.find(':');
			const std::string object = "objects." + entry.Name.substr(0, colon);
			function = object + "." + entry.Name.substr(colon + 1);
			list = object;
		}
		for (const std::string& argument : arguments)
		{
			list += list.empty() ? argument : ", " + argument;
		}
		return std::format("{}({})", function, list);
	}

	// Whether a call with `count` arguments is complete in one of the forms.
	bool IsComplete(const std::vector<ApiSignature>& forms, size_t count)
	{
		return std::ranges::any_of(forms, [count](const ApiSignature& form) {
			for (size_t index = count; index < form.Parameters.size(); ++index)
			{
				const ApiParameter& parameter = form.Parameters[index];
				if (!parameter.Optional && parameter.Type != "any" && parameter.Name != "...")
				{
					return false;
				}
			}
			return count <= form.Parameters.size();
		});
	}
}

TEST_CASE("Scripting: the types of every signature are ones that error messages are made for")
{
	ApiRegistry api;
	RegisterEngineScriptApi(api);
	const auto check = [](const ApiEntry& entry, std::string_view type) {
		CHECK_MESSAGE(Bindings::IsKnownArgumentType(type), entry.Name, ": unknown type ", std::string(type));
		for (const std::string_view member : Bindings::SplitArgumentType(type))
		{
			CHECK_MESSAGE(!Sample(member).empty(), entry.Name, ": no sample of ", std::string(member));
		}
	};
	for (const ApiEntry* entry : api.GetEntries())
	{
		if (IsCallable(*entry))
		{
			for (const ApiSignature& form : GetApiForms(*entry))
			{
				for (const ApiParameter& parameter : form.Parameters)
				{
					check(*entry, parameter.Type);
				}
			}
		}
		else if (entry->Kind == ApiEntryKind::Property)
		{
			// The keys of tables that scripts write are read by their functions, which report them.
			const std::string owner = entry->Name.substr(0, entry->Name.find('.'));
			if (!owner.ends_with("Definition") && owner != "RayHit" && owner != "PhysicsShape"
			    && owner != "PhysicsQueryOptions")
			{
				check(*entry, ParseApiSignature(*entry).Type);
			}
		}
		for (const std::string& annotation : entry->Annotations)
		{
			const size_t open = annotation.find('(');
			if (annotation.starts_with("operator ") && open != std::string::npos)
			{
				check(*entry, std::string_view(annotation).substr(open + 1, annotation.find(')') - open - 1));
			}
		}
	}
	CHECK_FALSE(Bindings::IsKnownArgumentType("Vec5"));
	CHECK_FALSE(Bindings::IsKnownArgumentType("number|Vec5"));
}

TEST_CASE("Scripting: every function reports arguments of a wrong type and missing ones in its own words")
{
	ApiFixture api;
	const ScopedLogCapture capture;
	size_t calls = 0;
	for (const ApiEntry* entry : api.Registry.GetEntries())
	{
		if (!IsCallable(*entry))
		{
			continue;
		}
		INFO(entry->Name);
		const std::vector<ApiSignature> forms = GetApiForms(*entry);
		for (const ApiSignature& form : forms)
		{
			std::vector<std::string> before;
			for (size_t position = 0; position < form.Parameters.size(); ++position)
			{
				const ApiParameter& parameter = form.Parameters[position];
				const std::string argument = std::format("{}: argument {}", entry->Name, position + 1);
				const auto call = [&](const std::string& value) {
					std::vector<std::string> arguments = before;
					arguments.push_back(value);
					++calls;
					return api.Error(Call(*entry, arguments));
				};
				// Whether any form takes this type here.
				const auto takenSomewhere = [&](std::string_view given) {
					return std::ranges::any_of(forms, [&](const ApiSignature& other) {
						return position < other.Parameters.size() && Takes(other.Parameters[position].Type, given);
					});
				};
				for (const auto& [type, value] : Wrong)
				{
					// The names of `load` are read as Lua reads them, which takes a number for a string.
					const bool converted =
						entry->Name == "load" && (type == "number" || type == "integer") && position > 0;
					if (takenSomewhere(type) || converted)
					{
						continue;
					}
					const std::string error = call(std::string(value));
					INFO(value, " -> ", error);
					CHECK(Contains(error, entry->Name));
					CHECK(Contains(error, ":12:"));
					// A constructor that counts says how many numbers it takes instead.
					const bool counted = entry->Kind == ApiEntryKind::Type && Contains(error, " arguments");
					if (!entry->OwnArgumentMessages && !counted)
					{
						CHECK(Contains(error, argument));
						CHECK(Contains(error, "got "));
					}
				}
				const bool required = !parameter.Optional && parameter.Type != "any" && parameter.Name != "...";
				// "At least one" of a list is asked for by the function itself.
				const bool list = position + 1 < form.Parameters.size() && form.Parameters[position + 1].Name == "...";
				if (required && !list && !IsComplete(forms, position) && !entry->OwnArgumentMessages)
				{
					for (const std::string_view value : { "", "nil" })
					{
						std::vector<std::string> arguments = before;
						if (!value.empty())
						{
							arguments.emplace_back(value);
						}
						const std::string error = api.Error(Call(*entry, arguments));
						INFO("missing -> ", error);
						// A constructor that counts says how many numbers it takes.
						const bool counted = entry->Kind == ApiEntryKind::Type && Contains(error, " arguments");
						CHECK((counted || (Contains(error, argument) && Contains(error, "is missing"))));
						CHECK((counted || !Contains(error, "got ")));
					}
				}
				// What the signature names, the function takes.
				for (const std::string_view member : Bindings::SplitArgumentType(parameter.Type))
				{
					const std::string error = call(Sample(member));
					INFO(std::string(member), " -> ", error);
					CHECK_FALSE(Contains(error, argument));
				}
				before.push_back(Sample(Bindings::SplitArgumentType(parameter.Type).front()));
			}
		}
		if (entry->Kind == ApiEntryKind::Method)
		{
			const size_t colon = entry->Name.find(':');
			const std::string object = "objects." + entry->Name.substr(0, colon);
			const std::string function = object + "." + entry->Name.substr(colon + 1);
			for (const std::string_view arguments : { "", "true" })
			{
				const std::string error = api.Error(std::format("{}({})", function, arguments));
				INFO(error);
				CHECK(Contains(error, entry->Name + ": call it with ':', not '.'"));
				CHECK(Contains(error, ":12:"));
			}
		}
	}
	CHECK(calls > 3000);
}

TEST_CASE("Scripting: properties and operators report values of a wrong type in their own words")
{
	ApiFixture api;
	size_t properties = 0;
	size_t operators = 0;
	for (const ApiEntry* entry : api.Registry.GetEntries())
	{
		INFO(entry->Name);
		const std::string owner = entry->Name.substr(0, entry->Name.find('.'));
		if (entry->Kind == ApiEntryKind::Property
		    && !api.Error(std::format("assert(objects.{} ~= nil)", owner)).empty())
		{
			continue; // a key of a table that scripts write, or of a result
		}
		if (entry->Kind == ApiEntryKind::Property)
		{
			const std::string type = ParseApiSignature(*entry).Type;
			const std::string target = "objects." + entry->Name;
			const std::string valid = api.Error(std::format("{} = {}", target, Sample(type)));
			const bool readOnly = Contains(valid, "is read-only");
			for (const auto& [name, value] : Wrong)
			{
				if (!readOnly && Takes(type, name))
				{
					continue;
				}
				const std::string error = api.Error(std::format("{} = {}", target, value));
				INFO(value, " -> ", error);
				CHECK(Contains(error, entry->Name + (readOnly ? " is read-only" : " must be ")));
				CHECK(Contains(error, ":12:"));
			}
			const std::string nil = api.Error(std::format("{} = nil", target));
			CHECK(Contains(nil, entry->Name));
			++properties;
			continue;
		}
		for (const std::string& annotation : entry->Annotations)
		{
			const size_t open = annotation.find('(');
			if (!annotation.starts_with("operator ") || open == std::string::npos)
			{
				continue;
			}
			const std::string_view operation = std::string_view(annotation).substr(9, open - 9);
			const std::string_view symbol = operation == "add" ? "+"
				: operation == "sub"                           ? "-"
				: operation == "mul"                           ? "*"
															   : "/";
			const std::string_view right =
				std::string_view(annotation).substr(open + 1, annotation.find(')') - open - 1);
			const std::string object = "objects." + entry->Name;
			for (const std::string_view value : { "true", "'wrong'", "{}", "nil", "StateMachine" })
			{
				for (const bool onTheLeft : { true, false })
				{
					const std::string error = api.Error(std::format(
						"local result = {} {} {}", onTheLeft ? object : std::string(value), symbol,
						onTheLeft ? std::string(value) : object));
					INFO(value, " -> ", error);
					CHECK(Contains(error, std::format("{} {}: the ", entry->Name, symbol)));
					CHECK(Contains(error, ":12:"));
				}
			}
			for (const std::string_view member : Bindings::SplitArgumentType(right))
			{
				const std::string error =
					api.Error(std::format("local result = {} {} {}", object, symbol, Sample(member)));
				CHECK_MESSAGE(error.empty(), error);
			}
			++operators;
		}
		if (entry->Kind == ApiEntryKind::Type && api.Error(std::format("assert(objects.{})", entry->Name)).empty())
		{
			// Assignments of what is not there.
			for (const std::string_view key : { "Nonsense", "[1]" })
			{
				const std::string error =
					api.Error(std::format("objects.{}{}{} = 1", entry->Name, key.starts_with('[') ? "" : ".", key));
				INFO(error);
				CHECK_FALSE(error.empty());
			}
		}
	}
	CHECK(properties > 15);
	CHECK(operators > 14);
}

TEST_CASE("Scripting: a call that fails late leaves the world as it was")
{
	ApiFixture api; // Error compares the world before and after
	for (const char* statement :
	     { "world:Spawn('A', { Transform = { Translation = 5 } })", "world:Spawn('A', { Transform = {}, Tag = 5 })",
	       "world:Spawn('A', { Transform = {}, Camera = { Nonsense = 1 } })", "world:Spawn({ Banana = {} })",
	       "entity:Add('Camera', { Nonsense = 1 })", "proxy.Translation = 5", "proxy.Nonsense = 5",
	       "entity:SetParent(entity)", "world:Emit('E', { print })", "world:Instantiate('Assets/None.gprefab')",
	       "world.Random:Int(5, 1)", "world.Random:Float(5, 1)", "Physics.SetVelocity(entity, Vec3(0 / 0, 0, 0))" })
	{
		const std::string error = api.Error(statement);
		INFO(statement, " -> ", error);
		CHECK(Contains(error, ":12:"));
	}
}

TEST_CASE("Scripting: an error out of a callback is the callback's, wherever it is caught")
{
	ScriptFixture fixture;
	fixture.Start("");
	// Each callback runs inside a function of the engine and makes a mistake with another one, or raises on its own.
	const auto check = [&](std::string_view around, std::string_view mistake, std::string_view expected) {
		std::string code(around);
		code.replace(code.find("MISTAKE"), 7, mistake);
		const std::string error =
			fixture.EvalError("local world = ...\nworld:Spawn('A', { Transform = {}, Tag = {} })\n" + code);
		INFO(code);
		CHECK_MESSAGE(Contains(error, std::format("(evaluate):4: {}", expected)), error);
	};
	for (const char* around :
	     { "for e in world:Query('Transform') do\nMISTAKE end",
	       "local m = StateMachine.New({ Field = 'S', Initial = 'A', States = { A = { Update = function()\nMISTAKE end "
	       "} } "
	       "}) m:Update(1, { S = '' }, 0)",
	       "local m = StateMachine.New({ Field = 'S', Initial = 'A', States = { A = { Enter = function()\nMISTAKE end "
	       "} } "
	       "}) m:Update(1, { S = '' }, 0)",
	       "for _ in SortedPairs({ b = 1, a = 2 }, function()\nMISTAKE end) do end",
	       "local ok, message = pcall(function()\nMISTAKE end) error(message, 0)",
	       "local _, message = coroutine.resume(coroutine.create(function()\nMISTAKE end)) error(message, 0)",
	       "coroutine.wrap(function()\nMISTAKE end)()",
	       "for e in world:Query('Transform') do pcall(e.Get, e)\nMISTAKE end",
	       "table.sort({ 2, 1 }, function()\nMISTAKE end)", "string.gsub('x', 'x', function()\nMISTAKE end)" })
	{
		check(around, "Vec3():Dot(1)", "Vec3:Dot: argument 1 ('other') must be a Vec3, got a number");
		check(around, "return Vec3().Nonsense", "Vec3 has no member 'Nonsense'");
		check(around, "world:Spawn({ Banana = {} })", "there is no component type 'Banana'");
		check(around, "error('mine')", "mine");
	}
}

TEST_CASE("Scripting: calls that fail leave nothing behind")
{
	ScriptFixture fixture;
	ScriptEngine& engine = fixture.Start("");
	const auto run = [&] {
		fixture.Eval(R"lua(
local world = ...
local entity, vector, pcall = world:Find("A") or world:Spawn("A"), Vec3(), pcall
for _ = 1, 300 do
	pcall(vector.Dot, vector, 1)
	pcall(function() return vector.Nonsense end)
	pcall(function() return entity.Nonsense end)
	pcall(function() return Key.Nonsense end)
	pcall(function() return vector + 1 end)
	pcall(function() vector.x = "a" end)
	pcall(world.Spawn, world, { Transform = { Translation = 5 } })
	pcall(StateMachine.New, 5)
end)lua");
		lua_gc(engine.GetLuaState(), LUA_GCCOLLECT);
		return engine.GetMemoryUsage();
	};
	run(); // the first errors make their metatables and grow the stack
	const size_t before = run();
	const uint64_t hash = fixture.Scene->ComputeStateHash();
	CHECK(run() <= before);
	CHECK(fixture.Scene->ComputeStateHash() == hash);
}

TEST_CASE("Scripting: argument errors read as the documentation does")
{
	ScriptFixture fixture;
	fixture.Start("");
	const auto error = [&](std::string_view code) {
		return fixture.EvalError("local world = ... local e = world:Spawn('E') " + std::string(code));
	};
	const auto check = [&](std::string_view code, std::string_view message) {
		const std::string actual = error(code);
		INFO(std::string(code));
		CHECK_MESSAGE(Contains(actual, std::string("(evaluate):1: ") + std::string(message)), actual);
	};
	check("world:Destroy('a')", "World:Destroy: argument 1 ('entity') must be an Entity, got a string");
	check("world:Destroy()", "World:Destroy: argument 1 ('entity') is missing, it must be an Entity");
	check("world.Destroy(e)", "World:Destroy: call it with ':', not '.': its object must be a World, got an Entity");
	check("return Math.Lerp('2', 2, 3)", "Math.Lerp: argument 1 ('a') must be a number, got a string");
	check("return Math.Clamp(nil, 2, 3)", "Math.Clamp: argument 1 ('value') is missing, it must be a number");
	check("return Vec3(1, 2, 3) + 'a'", "Vec3 +: the right operand must be a Vec3, got a string");
	check("return 'a' * Vec3()", "Vec3 *: the left operand must be a Vec3 or a number, got a string");
	check("return 1 / Vec3()", "Vec3 /: the left operand must be a Vec3, got a number");
	check("return Physics.Raycast(1)", "Physics.Raycast: argument 1 ('origin') must be a Vec3, got a number");
	check(
		"Test('x', function() end)",
		"Test: argument 2 ('definition') must be a TestDefinition (a table), got a function");
	check("return Quat.Euler('a')", "Quat.Euler: argument 1 ('x') must be a number or a Vec3, got a string");
	check(
		"return Input.IsKeyDown('a')",
		"Input.IsKeyDown: argument 1 ('key') must be a Key constant (Key.<name>), got a string");
	// What a function converts stays: integer parameters of the binding library take no float, not even a whole one,
	// and Lua's own math functions take numeric strings.
	check("return Mat4():Get(2.0, 1)", "Mat4:Get: argument 1 ('row') must be an integer, got the float 2.0");
	CHECK_NOTHROW(static_cast<void>(fixture.Eval("return math.random('3')")));
	check("return math.random('a')", "math.random: argument 1 ('m') must be an integer, got a string");
	// Messages that say more stay.
	check("world:Spawn(5)", "World:Spawn: expected a name and/or a table of components, got a number as argument 1");
	check("return math.random(5, 1)", "bad argument #2 to 'random' (interval is empty)");
	// Component fields and Lua's own errors name the engine's types too.
	check("e:Add('Transform').Translation = Vec2()", "Transform.Translation: expected a Vec3, got a Vec2");
	check("return Vec3() < Vec3()", "attempt to compare two Vec3 values");
	// The library says the same, and errors of callbacks are left alone.
	check("local t = Table.Copy() return t", "Table.Copy: argument 1 ('t') is missing, it must be a table");
	check(
		"local m = StateMachine.New({ Field = 'S', Initial = 'A', States = { A = {} } }) m.Get({})",
		"StateMachine:Get: call it with ':', not '.': its object must be a StateMachine, got a table");
}
