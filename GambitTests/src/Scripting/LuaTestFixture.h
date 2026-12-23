#pragma once

#include "Automation/AutomationFixture.h"

#include "Gambit/Automation/ProjectTests.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace Gambit::Tests
{
	// A temporary project whose Scripts and Tests a test writes, run by the Lua test runner.
	class LuaTestFixture : public AutomationFixture
	{
	public:
		LuaTestFixture() { CreateProject(); }

		void Write(std::string_view path, std::string_view text)
		{
			const std::filesystem::path file = GetProjectDirectory() / std::string(path);
			std::filesystem::create_directories(file.parent_path());
			std::ofstream stream(file, std::ios::binary);
			stream << text;
			REQUIRE(stream.good());
		}

		// Opens the project again, so that what was written is seen.
		void Reopen()
		{
			const Result<void> opened = Context.OpenProject(GetProjectDirectory());
			REQUIRE_MESSAGE(opened.HasValue(), (opened ? "" : opened.GetError().Message));
		}

		[[nodiscard]] LuaTestReport RunTests(const LuaTestOptions& options = {}, ScriptLimits limits = {})
		{
			Reopen();
			LuaTestRunnerSpecification specification = MakeLuaTestSpecification(Context);
			specification.Limits = limits;
			return LuaTestRunner(std::move(specification)).Run(options);
		}

		// Writes Tests/Test.lua and runs it.
		[[nodiscard]] LuaTestReport RunSource(std::string_view source, const LuaTestOptions& options = {})
		{
			Write("Tests/Test.lua", source);
			return RunTests(options);
		}
	};

	inline const LuaTestResult& FindTest(const LuaTestReport& report, std::string_view name)
	{
		const auto found = std::ranges::find(report.Tests, name, &LuaTestResult::Name);
		INFO(FormatSummary(report));
		REQUIRE(found != report.Tests.end());
		return *found;
	}
}
