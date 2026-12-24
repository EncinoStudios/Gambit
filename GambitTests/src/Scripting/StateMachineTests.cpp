#include <doctest/doctest.h>

#include "Scripting/ScriptTestSupport.h"

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr const char* Door = R"lua(
Component("Door", { State = "", Trace = Array(String), Time = 0.0 })
local function Note(door, text) door.Trace[#door.Trace + 1] = text end
local Machine = StateMachine.New({
	Field = "State",
	Initial = "Closed",
	States = {
		Closed = {
			Enter = function(entity, door) Note(door, "enter closed") end,
			Update = function(entity, door, dt)
				door.Time = door.Time + dt
				if door.Time > 0.03 then return "Open" end
			end,
			Exit = function(entity, door) Note(door, "exit closed") end,
		},
		Open = { Enter = function(entity, door) Note(door, "enter open " .. entity.Name) end },
	},
})
System("Doors", {
	OnUpdate = function(world, dt)
		for entity, door in world:Query("Door") do
			Machine:Update(entity, door, dt)
		end
	end,
})
function Current(world) return Machine:Get(world:Find("D"):Get("Door")) end
function Force(world, state)
	local entity = world:Find("D")
	Machine:Change(entity, entity:Get("Door"), state)
end
)lua";
}

TEST_CASE("Scripting: StateMachine keeps its state in a component field and runs the callbacks")
{
	ScriptFixture fixture;
	fixture.Start(Door);
	fixture.Eval("(...):Spawn('D', { Door = {} })");
	CHECK(fixture.Eval("return Current(...)") == ScriptValue(std::string("Closed")));

	fixture.Tick(3);
	CHECK(fixture.Eval("return Current(...)") == ScriptValue(std::string("Open")));
	CHECK(
		Strings(fixture.Eval("return { table.unpack((...):Find('D'):Get('Door').Trace) }"))
		== std::vector<std::string>{ "enter closed", "exit closed", "enter open D" });

	// A state without Exit or Update; changing back enters again.
	fixture.Eval("Force(..., 'Closed')");
	CHECK(fixture.Eval("return (...):Find('D'):Get('Door').State") == ScriptValue(std::string("Closed")));
	CHECK(Contains(fixture.EvalError("Force(..., 'Ajar')"), "there is no state 'Ajar'"));
	CHECK(fixture.Engine->GetErrors().empty());
}

TEST_CASE("Scripting: StateMachine.New checks its definition")
{
	ScriptFixture fixture;
	fixture.Create();
	const auto error = [&](std::string_view definition) {
		return fixture.EvalError("StateMachine.New(" + std::string(definition) + ")");
	};
	CHECK(Contains(error("5"), "(evaluate):1: StateMachine.New: argument 1 ('definition') must be"));
	CHECK(Contains(error("{ States = {}, Initial = 'A' }"), "Field must name"));
	CHECK(Contains(error("{ Field = 'S', Initial = 'A' }"), "States must be a table"));
	CHECK(Contains(error("{ Field = 'S', Initial = 'B', States = { A = {} } }"), "Initial must name one"));
	CHECK(Contains(error("{ Field = 'S', Initial = 'A', States = { A = { Entr = print } } }"), "unknown entry"));
	CHECK(Contains(error("{ Field = 'S', Initial = 'A', States = { A = 5 } }"), "maps names to tables"));
}

TEST_CASE("Scripting: StateMachine errors name the line of the script and what is wrong there")
{
	ScriptFixture fixture;
	fixture.Start("");
	// `machine` is on the line 2, the call that fails on the line 3.
	const auto error = [&](std::string_view states, std::string_view call) {
		return fixture.EvalError(std::format(
			"local world = ... local e = world:Spawn('A', {{ Transform = {{}}, Tag = {{}} }})\n"
			"local m = StateMachine.New({{ Field = 'State', Initial = 'A', States = {{ {} }} }})\n{}",
			states, call));
	};
	// A component without the field, and values that are no component.
	CHECK(Contains(
		error("A = {}", "m:Update(e, e:Get('Transform'), 0)"), "(evaluate):3: Transform has no field 'State'"));
	for (const auto& [value, name] : { std::pair("Vec3()", "a Vec3"), std::pair("e", "an Entity"),
	                                   std::pair("world", "a World"), std::pair("5", "a number") })
	{
		const std::string wrong = std::string("argument 1 ('component') must be a Component, got ") + name;
		CHECK_MESSAGE(
			Contains(error("A = {}", std::format("m:Get({})", value)), "(evaluate):3: StateMachine:Get: " + wrong),
			value);
	}
	// What a callback answers is not an argument of the script's call.
	CHECK(Contains(
		error("A = { Update = function() return 5 end }", "m:Update(e, { State = '' }, 0)"),
		"(evaluate):3: StateMachine:Update: Update of the state 'A' must return the name of a state or nothing, got a "
		"number"));
	CHECK(Contains(
		error("A = { Update = function() return 'B' end }", "m:Update(e, { State = '' }, 0)"),
		"(evaluate):3: StateMachine: there is no state 'B', which Update of the state 'A' returned"));
	// The component holds a state that the machine does not have.
	CHECK(Contains(
		error("A = {}", "m:Update(e, { State = 'C' }, 0)"), "(evaluate):3: StateMachine: there is no state 'C'"));
	CHECK(Contains(
		error("A = {}", "m:Change(e, { State = 'A' }, 'C')"), "(evaluate):3: StateMachine: there is no state 'C'"));
	CHECK(Contains(error("A = {}", "m:Update(e, {}, 0)"), "(evaluate):3: StateMachine: there is no state 'nil'"));
	CHECK(Contains(error("A = {}", "return m.Name"), "(evaluate):3: StateMachine has no member 'Name'"));
	// Keys of the definition that have no order.
	CHECK(Contains(
		fixture.EvalError("StateMachine.New({ [print] = 1 })"),
		"(evaluate):1: StateMachine.New: the keys of the definition are Field, Initial and States"));
	CHECK(Contains(
		fixture.EvalError("StateMachine.New({ Field = 'S', Initial = 'A', States = { [print] = {} } })"),
		"(evaluate):1: StateMachine.New: States maps names to tables"));
	CHECK(
		Contains(fixture.EvalError("StateMachine.New({ Field = 'S', States = { A = {} } })"), "Initial must name one"));
	CHECK(
		Contains(fixture.EvalError("Table.Keys({ [print] = 1 })"), "(evaluate):1: Table.Keys: a key of type function"));
}
