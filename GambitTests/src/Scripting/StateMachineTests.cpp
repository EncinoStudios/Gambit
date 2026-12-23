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
