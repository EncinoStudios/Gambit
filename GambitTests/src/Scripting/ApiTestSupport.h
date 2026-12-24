#pragma once

#include "Scripting/ScriptTestSupport.h"

#include "Gambit/Audio/AudioSystem.h"
#include "Gambit/Audio/LuaBindings.h"
#include "Gambit/ECS/Systems/TransformSystem.h"
#include "Gambit/Physics/PhysicsSystem.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/Bindings/TestContext.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <doctest/doctest.h>

#include <cctype>
#include <format>
#include <string>
#include <string_view>

namespace Gambit::Tests
{
	// The errors of every call: the engine's words only.
	inline void CheckWords(const std::string& message)
	{
		for (const std::string_view word : { "userdata", "stack index", "std::", "Gambit::", "bad argument into" })
		{
			CHECK_MESSAGE(!Contains(message, word), message);
		}
		// "sol", "sol:" and "sol.Gambit", but not "absolute".
		for (size_t found = message.find("sol"); found != std::string::npos; found = message.find("sol", found + 1))
		{
			const auto letter = [&](size_t index) {
				return index < message.size() && std::isalpha(static_cast<unsigned char>(message[index])) != 0;
			};
			CHECK_MESSAGE((letter(found + 3) || (found > 0 && letter(found - 1))), message);
		}
	}

	// The whole API of the engine in a world with physics and audio, for tests that walk the ApiRegistry.
	struct ApiFixture
	{
		ApiRegistry Registry;
		ScriptFixture Fixture;
		Ref<Bindings::TestRun> Run;

		ApiFixture()
		{
			RegisterEngineScriptApi(Registry);
			Registry.RegisterBinder("Test", [this](ScriptBindingContext& context) {
				context.GetLua().set_function("MakeTestContext", [this](sol::this_state state) {
					Bindings::TestRunSettings settings;
					settings.Timeout = 3;
					settings.Step = TimeStep(1.0f / 60.0f);
					settings.MaxWork = 1'000'000'000;
					Run = CreateRef<Bindings::TestRun>(*Fixture.Engine, *Fixture.Scene, settings);
					Bindings::PushTestContext(state, Run);
					return sol::stack::pop<sol::object>(state);
				});
				context.GetLua().set_function("MakeAudioSound", [this](sol::this_state state) {
					PushAudioSound(state, *Fixture.Engine, 1);
					return sol::stack::pop<sol::object>(state);
				});
				context.GetLua().set_function(
					"StateHash", [this] { return std::format("{:016X}", Fixture.Scene->ComputeStateHash()); });
			});
			REQUIRE(Fixture.Scene->GetScheduler().AddSystem(CreateScope<TransformSystem>()));
			REQUIRE(AttachPhysics(*Fixture.Scene, {}));
			REQUIRE(AttachAudio(*Fixture.Scene, {}));
			ScriptEngineSpecification specification = Fixture.MakeSpecification();
			specification.Api = &Registry;
			Fixture.Create(std::move(specification)).FinishLoading();
		}

		// The error of a statement that runs with the objects of the API at hand; empty when it succeeds. The
		// statement is on the line 12 of the chunk. A statement that fails must leave the world as it was.
		std::string Error(std::string_view statement)
		{
			const Result<ScriptValue> value = Fixture.Engine->Evaluate(std::format(
				R"lua(
local world = ...
local entity = world:Spawn("Probe", {{ Transform = {{}} }})
local objects = {{
	Vec2 = Vec2(), Vec3 = Vec3(), Vec4 = Vec4(), Quat = Quat(), Color = Color(), Mat4 = Mat4(), World = world,
	Random = world.Random, Entity = entity, Component = entity:Get("Transform"), TestContext = MakeTestContext(), AudioSound = MakeAudioSound(),
	StateMachine = StateMachine.New({{ Field = "Name", Initial = "A", States = {{ A = {{}} }} }}),
}}
local proxy, machine = objects.Component, {{ Name = "" }}
objects.Component = machine
local before = StateHash() local succeeded, message = pcall(function()
{}
end)
assert(succeeded or StateHash() == before, "the call failed after it had changed the world")
assert(succeeded or machine.Name == "", "the call failed after it had changed its argument")
if not succeeded then error(message, 0) end)lua",
				statement));
			std::string error = value ? std::string() : value.GetError().Message;
			CheckWords(error);
			return error;
		}
	};
}
