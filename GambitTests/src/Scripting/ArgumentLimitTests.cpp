#include "Scripting/ScriptTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Audio/LuaBindings.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/ApiSignature.h"
#include "Gambit/Scripting/Bindings/TestContext.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <doctest/doctest.h>

#include <format>
#include <string>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	void BindTestContextMaker(ScriptBindingContext& context)
	{
		context.GetLua().set_function("MakeTestContext", [](sol::this_state state) {
			Bindings::PushTestContext(state, nullptr);
			return sol::stack::pop<sol::object>(state);
		});
		context.GetLua().set_function("MakeAudioSound", [engine = &context.GetEngine()](sol::this_state state) {
			PushAudioSound(state, *engine, 1);
			return sol::stack::pop<sol::object>(state);
		});
	}
}

TEST_CASE("Scripting: every function and method of the API refuses arguments it does not take")
{
	ApiRegistry api;
	RegisterEngineScriptApi(api);
	api.RegisterBinder("Test", &BindTestContextMaker);
	ScriptFixture fixture;
	ScriptEngineSpecification specification = fixture.MakeSpecification();
	specification.Api = &api;
	fixture.Create(std::move(specification)).FinishLoading();

	size_t checked = 0;
	for (const ApiEntry* entry : api.GetEntries())
	{
		const std::optional<size_t> most = GetMaxArgumentCount(*entry);
		if ((entry->Kind != ApiEntryKind::Function && entry->Kind != ApiEntryKind::Method) || !most)
		{
			continue;
		}
		std::string arguments = "1";
		for (size_t index = 0; index < *most; ++index)
		{
			arguments += ", 1";
		}
		std::string call = std::format("{}({})", entry->Name, arguments);
		if (entry->Kind == ApiEntryKind::Method)
		{
			const size_t colon = entry->Name.find(':');
			call = std::format("objects.{}", call);
			REQUIRE(colon != std::string::npos);
		}
		INFO(call);
		const std::string error = fixture.EvalError(std::format(
			R"lua(
local world = ...
local objects = {{
	Vec2 = Vec2(), Vec3 = Vec3(), Vec4 = Vec4(), Quat = Quat(), Color = Color(), Mat4 = Mat4(), World = world,
	Random = world.Random, Entity = world:Spawn("Probe"), TestContext = MakeTestContext(), AudioSound = MakeAudioSound(),
	StateMachine = StateMachine.New({{ Field = "State", Initial = "A", States = {{ A = {{}} }} }}),
}}
{})lua",
			call));
		CHECK_MESSAGE(Contains(error, "argument"), error);
		CHECK_MESSAGE(Contains(error, entry->Name.substr(0, entry->Name.find_first_of(".:"))), error);
		CHECK_MESSAGE(Contains(error, ":8:"), error); // the line of the call
		++checked;
	}
	CHECK(checked > 130);
}

TEST_CASE("Scripting: nil for an argument that is not taken and any number of variadic ones are fine")
{
	ScriptFixture fixture;
	fixture.Start("");
	CHECK_NOTHROW(static_cast<void>(fixture.Eval("return Math.Clamp(5, 1, 3, nil, nil) == 3")));
	CHECK_NOTHROW(static_cast<void>(fixture.Eval("local world = ... return world:Find('x', nil) == nil")));
	CHECK_NOTHROW(static_cast<void>(fixture.Eval("Log.Info(1, 2, 3, 4, 5, 6, 7, 8, 9)")));
	CHECK(Contains(fixture.EvalError("return Math.Clamp(5, 1, 3, 4)"), "Math.Clamp: takes at most 3 arguments, got 4"));
	CHECK(Contains(
		fixture.EvalError("local world = ... return world:Find('x', nil, 2)"),
		"World:Find: takes at most 1 argument, got 3"));
	CHECK(Contains(
		fixture.EvalError("return StateMachine.New({ Field = 'S', Initial = 'A', States = { A = {} }, Start = 1 })"),
		"unknown key 'Start'"));
}
