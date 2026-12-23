#pragma once

#include "Gambit/Core/Base.h"
#include "Gambit/Core/Result.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Scripting/LuaTestReport.h"
#include "Gambit/Scripting/ScriptProject.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Gambit
{
	class Project;
	class TypeRegistry;

	// How many ticks a test may run when it does not say (Test's Timeout), and at most.
	inline constexpr uint64_t DefaultLuaTestTimeout = 3600;
	inline constexpr uint64_t MaxLuaTestTimeout = 1'000'000;

	struct LuaTestRunnerSpecification
	{
		// The project whose tests run; it and the registry (the one the project was opened with) must outlive the
		// runner.
		const Project* ProjectData = nullptr;
		TypeRegistry* Types = nullptr;
		// A fresh simulation world of the scene file (an empty world for ""), started from `seed`, with the project's
		// scripts attached as `scripts` says: how the host starts every simulation (EditorContext).
		std::function<Result<Scope<World>>(std::string_view scene, uint64_t seed, const ScriptAttachOptions& scripts)>
			CreateWorld;
		ScriptLimits Limits;
	};

	struct LuaTestOptions
	{
		std::string Filter; // only tests whose name contains it
		std::string Tag;    // only tests with this tag
		// Run every test twice and compare the state hash of every tick.
		bool VerifyDeterminism = false;
	};

	// The tests a project declares, and the scripts that failed to load.
	struct LuaTestList
	{
		std::vector<ScriptTestDeclaration> Tests; // in the order they were declared
		std::vector<LuaTestMessage> LoadErrors;
	};

	// Finds and runs the Lua tests of a project (D-041, D-095): every test in a fresh Lua state and a fresh world.
	// Nothing a test does can end the process, hang the runner or reach another test (D-064).
	class LuaTestRunner
	{
	public:
		explicit LuaTestRunner(LuaTestRunnerSpecification specification);

		// The tests of the project's Scripts and Tests directories that match the options. Fails when the scripts
		// cannot be loaded at all; scripts that fail are in LoadErrors.
		[[nodiscard]] Result<LuaTestList> Discover(const LuaTestOptions& options = {}) const;
		// Runs the matching tests. A script that does not load and no matching test are failures of the run
		// (LuaTestReport::Problem).
		[[nodiscard]] LuaTestReport Run(const LuaTestOptions& options = {}) const;

	private:
		LuaTestRunnerSpecification m_Specification;
	};
}
