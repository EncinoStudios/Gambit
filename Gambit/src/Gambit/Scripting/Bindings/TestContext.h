#pragma once

#include "Gambit/Core/Base.h"
#include "Gambit/Core/TimeStep.h"
#include "Gambit/Scripting/Bindings/BindingSupport.h"
#include "Gambit/Scripting/LuaTestReport.h"
#include "Gambit/Scripting/TestInput.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The `t` that a test's Run function receives (TestBindings.cpp) and what the runner reads from it (LuaTestRunner).

namespace Gambit::Bindings
{
	struct TestRunSettings
	{
		uint64_t Timeout = 0; // ticks t:Tick and t:WaitUntil may run
		TimeStep Step{ 0.0f };
		bool RecordHashes = false; // from the start; t:RecordReplay turns it on for the rest of the run
		uint64_t MaxWork = 0;      // of all script calls of the test together, ticks included
	};

	// One run of one test.
	struct TestRun
	{
		TestRun(ScriptEngine& engine, World& world, const TestRunSettings& settings)
			: Engine(&engine), Scene(&world), Settings(settings), Input(engine.GetSpecification().Actions)
		{}

		ScriptEngine* Engine = nullptr; // null once the run is over
		World* Scene = nullptr;         // null once the run is over
		TestRunSettings Settings;
		TestInput Input;
		uint64_t Ticks = 0;
		uint64_t TickWork = 0; // what the ticks themselves are charged
		bool InTick = false;
		// Run has returned and the systems are being destroyed: expectations still count, ticks are over.
		bool Finished = false;
		uint64_t Expectations = 0; // checked so far, whether or not they held
		bool ReplayRequested = false;
		std::vector<std::pair<uint64_t, uint64_t>> Hashes; // the world's tick and state hash
		std::vector<LuaTestMessage> Failures;
		uint64_t DroppedFailures = 0;
		std::vector<std::string> Log;
		size_t LogBytes = 0;
		// Why the runner stopped the test: it ran out of time or work, it called t:Skip, or it asked for a tick where
		// none can run (an error). The test cannot catch it, or it would pass without what it asked for.
		std::optional<LuaTestMessage> Stopped;
		std::optional<std::string> SkipReason;

		void RecordHash();
	};

	// The object behind `t`. A module adds its own test helpers to it with AddTestMethod.
	struct ScriptTestContext
	{
		Ref<TestRun> Run;
	};

	// The run of `t`, for a method that needs a running test: raises a script error once the test is over.
	TestRun& RequireTestRun(const ScriptTestContext& context, lua_State* lua);

	// Records an expectation, and its failure in the words of `what` at the line of the test when it does not hold.
	// Returns `held`, like t:Expect.
	bool RecordExpectation(const ScriptTestContext& context, lua_State* lua, bool held, std::string_view what);

	inline constexpr const char* TestContextTypeKey = "Gambit.TestContext"; // in the Lua registry

	// Adds t:<name> from the binder of a module, which must be registered after RegisterTestApi. `function` takes a
	// `const ScriptTestContext&`, its arguments and a sol::this_state. Document it as "TestContext:<name>".
	template<typename Function>
	void AddTestMethod(ScriptBindingContext& context, std::string_view name, Function&& function)
	{
		sol::usertype<ScriptTestContext> type =
			context.GetLua().registry().get<sol::usertype<ScriptTestContext>>(TestContextTypeKey);
		type[name] = std::forward<Function>(function);
	}

	// The error message without the locations that Lua and the engine put in front of it ("Tests/Spin.lua:12: ").
	[[nodiscard]] std::string_view WithoutLocation(std::string_view message) noexcept;

	// Pushes the context object of `run`; a null run makes an object that only answers which members it has.
	void PushTestContext(lua_State* state, Ref<TestRun> run);

	// TestContext. TestBindings.cpp.
	void RegisterTestApi(ApiRegistry& registry);
}
