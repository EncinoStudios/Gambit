#pragma once

#include "Gambit/Core/Base.h"
#include "Gambit/Core/TimeStep.h"
#include "Gambit/Scripting/Bindings/BindingSupport.h"
#include "Gambit/Scripting/LuaTestReport.h"
#include "Gambit/Scripting/TestInput.h"

#include <cstdint>
#include <optional>
#include <string>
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
		bool ReplayRequested = false;
		std::vector<std::pair<uint64_t, uint64_t>> Hashes; // the world's tick and state hash
		std::vector<LuaTestMessage> Failures;
		uint64_t DroppedFailures = 0;
		std::vector<std::string> Log;
		size_t LogBytes = 0;
		// Why the runner stopped the test: it ran out of time or work, or it called t:Skip.
		std::optional<LuaTestMessage> Stopped;
		std::optional<std::string> SkipReason;

		void RecordHash();
	};

	// Pushes the context object of `run`; a null run makes an object that only answers which members it has.
	void PushTestContext(lua_State* state, Ref<TestRun> run);

	// TestContext. TestBindings.cpp.
	void RegisterTestApi(ApiRegistry& registry);
}
