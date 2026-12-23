#pragma once

#include "Gambit/Core/Base.h"
#include "Gambit/Scripting/ScriptEngine.h"
#include "Gambit/Serialization/Json.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// What a run of the Lua tests found (D-041), and the forms it is reported in: JSON for tools, JUnit XML for CI systems
// and a short text for people and agents.

namespace Gambit
{
	enum class LuaTestStatus : uint8_t
	{
		Passed,
		Failed, // an expectation did not hold, the test ran out of time, lacked data or is not deterministic
		Error,  // a script raised an error: the test, a system or a callback
		Skipped // the test called t:Skip
	};

	// "passed", "failed", "error", "skipped".
	[[nodiscard]] std::string_view ToString(LuaTestStatus status) noexcept;

	// One thing that went wrong, with where and when.
	struct LuaTestMessage
	{
		bool IsError = false; // a script error rather than a failed expectation
		std::string File;     // "Tests/Spin.lua"; empty when unknown
		int32_t Line = 0;     // 0 when unknown
		std::string Message;  // without the location
		std::string Traceback;
		uint64_t Tick = 0; // the world's tick when it happened
	};

	struct LuaTestResult
	{
		std::string Name;
		std::string File;
		int32_t Line = 0;
		std::vector<std::string> Tags;
		LuaTestStatus Status = LuaTestStatus::Passed;
		// Failed expectations in the order they happened, then errors. At most MaxLuaTestMessages of each are kept.
		std::vector<LuaTestMessage> Messages;
		uint64_t DroppedMessages = 0; // those beyond the limit
		std::vector<std::string> Log; // what t:Log wrote
		std::string SkipReason;
		uint64_t Seed = 0;
		uint64_t Ticks = 0; // run by t:Tick and t:WaitUntil
		// Checked by the test, whether or not they held. A test without any proves only that no script raised an error.
		uint64_t Expectations = 0;
		double Seconds = 0.0; // wall clock, for people; it never reaches the simulation
	};

	inline constexpr size_t MaxLuaTestMessages = 50;

	struct LuaTestSummary
	{
		size_t Total = 0;
		size_t Passed = 0;
		size_t Failed = 0;
		size_t Errors = 0;
		size_t Skipped = 0;
		size_t Unchecked = 0; // passed without checking an expectation
	};

	struct LuaTestReport
	{
		std::string Project;
		std::vector<LuaTestResult> Tests;
		// Scripts that failed to load. No test runs then.
		std::vector<LuaTestMessage> LoadErrors;
		// Why the run as a whole failed: a script did not load or no test matched. Empty when the tests ran.
		std::string Problem;
		double Seconds = 0.0;

		[[nodiscard]] LuaTestSummary Summarize() const noexcept;
		// Whether tests ran and none failed or raised an error.
		[[nodiscard]] bool Succeeded() const noexcept;
	};

	// { total, passed, failed, errors, skipped, unchecked, durationSeconds, problem?, loadErrors, tests: [...] }
	[[nodiscard]] Json ToJson(const LuaTestReport& report);
	// A JUnit XML document that is well-formed whatever the names and messages hold.
	[[nodiscard]] std::string ToJUnitXml(const LuaTestReport& report);
	// One line per failure (errors with their traceback below) and a last line with the counts.
	[[nodiscard]] std::string FormatSummary(const LuaTestReport& report);
}
