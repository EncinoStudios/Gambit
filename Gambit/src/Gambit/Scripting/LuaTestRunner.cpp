#include "gbpch.h"

#include "Gambit/Scripting/LuaTestRunner.h"

#include "Gambit/Project/Project.h"
#include "Gambit/Scripting/Bindings/TestContext.h"

#include <chrono>
#include <limits>

namespace Gambit
{
	namespace
	{
		// What all calls of one test may do together, as a multiple of what one call may do.
		constexpr uint64_t WorkPerTest = 100;

		using Clock = std::chrono::steady_clock; // for the report only; the simulation counts ticks

		double SecondsSince(Clock::time_point start)
		{
			return std::chrono::duration<double>(Clock::now() - start).count();
		}

		// A script error as a message of a report: its location apart from its words.
		LuaTestMessage FromScriptError(const ScriptError& error, std::string_view context)
		{
			LuaTestMessage message;
			message.IsError = true;
			message.File = error.File;
			message.Line = error.Line;
			message.Traceback = error.Traceback;
			message.Tick = error.Tick;
			std::string_view text = error.Message;
			const std::string location = std::format("{}:{}: ", error.File, error.Line);
			if (!error.File.empty() && text.starts_with(location))
			{
				text.remove_prefix(location.size());
			}
			message.Message = context.empty() ? std::string(text) : std::format("{}: {}", context, text);
			return message;
		}

		bool Matches(const ScriptTestDeclaration& test, const LuaTestOptions& options)
		{
			return test.Name.find(options.Filter) != std::string::npos
				&& (options.Tag.empty() || std::ranges::find(test.Tags, options.Tag) != test.Tags.end());
		}

		std::vector<std::string> ScriptComponentNames(const TypeRegistry& types)
		{
			std::vector<std::string> names;
			for (const ComponentInfo* info : types.GetComponents())
			{
				if (info->IsDynamic())
				{
					names.push_back(info->GetName());
				}
			}
			return names; // sorted, like GetComponents
		}

		// The components that only test scripts declare leave the registry with the run that registered them.
		class ScopedTestComponents
		{
		public:
			explicit ScopedTestComponents(TypeRegistry& types)
				: m_Types(types), m_Before(ScriptComponentNames(types))
			{}

			~ScopedTestComponents()
			{
				std::vector<std::string> added;
				std::ranges::set_difference(ScriptComponentNames(m_Types), m_Before, std::back_inserter(added));
				UnloadProjectScriptSchemas(m_Types, added);
			}

			ScopedTestComponents(const ScopedTestComponents&) = delete;
			ScopedTestComponents& operator=(const ScopedTestComponents&) = delete;

		private:
			TypeRegistry& m_Types;
			std::vector<std::string> m_Before;
		};

		// One run of one test in its own world: what it recorded and what went wrong.
		struct Execution
		{
			std::vector<LuaTestMessage> Failures;
			std::vector<LuaTestMessage> Errors;
			uint64_t DroppedMessages = 0;
			std::vector<std::string> Log;
			std::optional<std::string> SkipReason;
			std::vector<std::pair<uint64_t, uint64_t>> Hashes;
			bool ReplayRequested = false;
			uint64_t Ticks = 0;

			[[nodiscard]] LuaTestStatus Status() const noexcept
			{
				if (!Errors.empty())
				{
					return LuaTestStatus::Error;
				}
				if (!Failures.empty())
				{
					return LuaTestStatus::Failed;
				}
				return SkipReason.has_value() ? LuaTestStatus::Skipped : LuaTestStatus::Passed;
			}

			// The first thing that went wrong, for the comparison of two runs.
			[[nodiscard]] std::string Outcome() const
			{
				const std::vector<LuaTestMessage>& messages = Errors.empty() ? Failures : Errors;
				return messages.empty() ? std::string(ToString(Status()))
										: std::format("{}: {}", ToString(Status()), messages.front().Message);
			}
		};

		Execution MakeError(const ScriptTestDeclaration& test, std::string message)
		{
			Execution execution;
			LuaTestMessage error;
			error.IsError = true;
			error.File = test.Location.File;
			error.Line = test.Location.Line;
			error.Message = std::move(message);
			execution.Errors.push_back(std::move(error));
			return execution;
		}

		Execution Execute(
			const LuaTestRunnerSpecification& specification, const ScriptTestDeclaration& test, uint64_t seed,
			bool recordHashes)
		{
			const ProjectSettings& settings = specification.ProjectData->GetSettings();
			ScriptAttachOptions scripts;
			scripts.IncludeTests = true;
			scripts.Limits = specification.Limits;

			Result<Scope<World>> created = specification.CreateWorld(test.Scene, seed, scripts);
			if (!created)
			{
				return MakeError(test, std::format("cannot start the test: {}", created.GetError().Message));
			}
			Scope<World> world = std::move(*created);
			ScriptEngine* found = ScriptEngine::Find(*world);
			if (found == nullptr)
			{
				return MakeError(test, "cannot start the test: the world has no scripts");
			}
			const Ref<ScriptEngine> engine = found->shared_from_this();
			const std::span<const ScriptTestDeclaration> declared = engine->GetTests();
			const auto declaration = std::ranges::find(declared, test.Name, &ScriptTestDeclaration::Name);
			if (declaration == declared.end())
			{
				return MakeError(test, "the scripts did not declare the test again: declarations must not vary");
			}

			Bindings::TestRunSettings runSettings;
			runSettings.Timeout = test.Timeout.value_or(DefaultLuaTestTimeout);
			runSettings.Step = TimeStep(1.0f / static_cast<float>(settings.SimulationHz));
			runSettings.RecordHashes = recordHashes;
			const uint64_t perCall = specification.Limits.InstructionsPerCall;
			runSettings.MaxWork = perCall > std::numeric_limits<uint64_t>::max() / WorkPerTest
				? std::numeric_limits<uint64_t>::max()
				: perCall * WorkPerTest;
			const Ref<Bindings::TestRun> run = CreateRef<Bindings::TestRun>(*engine, *world, runSettings);
			engine->SetInputSource(&run->Input);
			if (recordHashes)
			{
				run->RecordHash();
			}

			const std::string context = std::format("test '{}'", test.Name);
			{
				lua_State* lua = engine->GetLuaState();
				const Bindings::ScriptDeclarations& declarations = Bindings::GetDeclarations(*engine);
				const sol::lua_table& definition =
					declarations.TestDefinitions[static_cast<size_t>(declaration - declared.begin())];
				const sol::object function = definition.raw_get<sol::object>("Run");
				if (function.get_type() != sol::type::function || lua_checkstack(lua, 3) == 0)
				{
					engine->SetInputSource(nullptr);
					return MakeError(test, "cannot call the test's Run function");
				}
				function.push(lua);
				Bindings::PushTestContext(lua, run);
				// The error is recorded by the engine.
				static_cast<void>(CallScriptFunction(*engine, 1, 0, context));
			}
			const bool budgetExceeded = Bindings::IsCallBudgetExceeded(*engine);

			// What the test changed after its last tick belongs to the replay check too.
			if (run->Settings.RecordHashes)
			{
				run->RecordHash();
			}

			Execution execution;
			execution.Ticks = run->Ticks;
			execution.Hashes = std::move(run->Hashes);
			execution.ReplayRequested = run->ReplayRequested;
			execution.Log = std::move(run->Log);
			execution.SkipReason = run->SkipReason;
			execution.Failures = std::move(run->Failures);
			execution.DroppedMessages = run->DroppedFailures;
			const bool stopped = run->Stopped.has_value() || run->SkipReason.has_value();
			if (run->Stopped.has_value())
			{
				execution.Failures.push_back(std::move(*run->Stopped));
			}

			// The test is over: what still holds `t` finds that out. OnDestroy runs now, while errors are collected.
			run->Engine = nullptr;
			run->Scene = nullptr;
			engine->SetInputSource(nullptr);
			const uint64_t lastTick = world->GetTick();
			world->GetScheduler().RemoveAllSystems();

			bool testFailed = false;
			for (const ScriptError& error : engine->GetErrors())
			{
				const bool ofTest = error.Context == context;
				testFailed = testFailed || ofTest;
				if (ofTest && stopped)
				{
					continue; // the runner stopped it, and says why itself
				}
				if (execution.Errors.size() >= MaxLuaTestMessages)
				{
					++execution.DroppedMessages;
					continue;
				}
				execution.Errors.push_back(FromScriptError(error, ofTest ? std::string_view() : error.Context));
			}
			if (budgetExceeded && !stopped && !testFailed)
			{
				LuaTestMessage error;
				error.IsError = true;
				error.File = test.Location.File;
				error.Line = test.Location.Line;
				error.Message = "instruction limit exceeded: an endless loop whose error the test caught";
				error.Tick = lastTick;
				execution.Errors.push_back(std::move(error));
			}
			world.reset();
			return execution;
		}

		// A failure when the second run of a test did not do what the first did.
		std::optional<LuaTestMessage>
		Compare(const ScriptTestDeclaration& test, const Execution& first, const Execution& second)
		{
			LuaTestMessage message;
			message.File = test.Location.File;
			message.Line = test.Location.Line;
			const size_t common = std::min(first.Hashes.size(), second.Hashes.size());
			for (size_t index = 0; index < common; ++index)
			{
				if (first.Hashes[index] != second.Hashes[index])
				{
					message.Tick = first.Hashes[index].first;
					message.Message = std::format(
						"not deterministic: the state hash first differs at tick {} (first run 0x{:016X}, second run "
						"0x{:016X})",
						message.Tick, first.Hashes[index].second, second.Hashes[index].second);
					return message;
				}
			}
			if (first.Hashes.size() != second.Hashes.size())
			{
				message.Tick = common > 0 ? first.Hashes[common - 1].first : 0;
				message.Message = std::format(
					"not deterministic: the first run ran {} ticks and the second {}", first.Ticks, second.Ticks);
				return message;
			}
			if (first.Outcome() != second.Outcome())
			{
				message.Message = std::format(
					"not deterministic: the two runs ended differently (first: {}; second: {})", first.Outcome(),
					second.Outcome());
				return message;
			}
			return std::nullopt;
		}

		LuaTestResult
		RunTest(const LuaTestRunnerSpecification& specification, const ScriptTestDeclaration& test, bool verify)
		{
			const Clock::time_point start = Clock::now();
			LuaTestResult result;
			result.Name = test.Name;
			result.File = test.Location.File;
			result.Line = test.Location.Line;
			result.Tags = test.Tags;
			result.Seed = test.Seed.value_or(specification.ProjectData->GetSettings().DefaultSeed);

			Execution execution;
			if (test.Timeout.value_or(DefaultLuaTestTimeout) > MaxLuaTestTimeout)
			{
				execution = MakeError(test, std::format("Timeout may be at most {} ticks", MaxLuaTestTimeout));
			}
			else
			{
				execution = Execute(specification, test, result.Seed, verify);
				if (verify || execution.ReplayRequested)
				{
					const Execution replay = Execute(specification, test, result.Seed, verify);
					if (std::optional<LuaTestMessage> difference = Compare(test, execution, replay))
					{
						execution.Failures.push_back(std::move(*difference));
					}
				}
			}

			result.Status = execution.Status();
			result.Ticks = execution.Ticks;
			result.Messages = std::move(execution.Failures);
			result.Messages.insert(
				result.Messages.end(), std::make_move_iterator(execution.Errors.begin()),
				std::make_move_iterator(execution.Errors.end()));
			result.DroppedMessages = execution.DroppedMessages;
			result.Log = std::move(execution.Log);
			result.SkipReason = execution.SkipReason.value_or(std::string());
			result.Seconds = SecondsSince(start);
			return result;
		}

		Result<LuaTestList> List(const LuaTestRunnerSpecification& specification, const LuaTestOptions& options)
		{
			Result<Ref<ScriptEngine>> engine =
				DiscoverProjectTests(*specification.ProjectData, *specification.Types, specification.Limits);
			if (!engine)
			{
				return engine.GetError();
			}
			LuaTestList list;
			for (const ScriptTestDeclaration& test : (*engine)->GetTests())
			{
				if (Matches(test, options))
				{
					list.Tests.push_back(test);
				}
			}
			for (const ScriptError& error : (*engine)->GetErrors())
			{
				list.LoadErrors.push_back(FromScriptError(error, error.Context));
			}
			return list;
		}
	}

	LuaTestRunner::LuaTestRunner(LuaTestRunnerSpecification specification)
		: m_Specification(std::move(specification))
	{
		GB_CORE_ASSERT(
			m_Specification.ProjectData != nullptr && m_Specification.Types != nullptr
				&& m_Specification.CreateWorld != nullptr,
			"the test runner needs a project, its registry and a way to make worlds");
	}

	Result<LuaTestList> LuaTestRunner::Discover(const LuaTestOptions& options) const
	{
		const ScopedTestComponents components(*m_Specification.Types);
		return List(m_Specification, options);
	}

	LuaTestReport LuaTestRunner::Run(const LuaTestOptions& options) const
	{
		const Clock::time_point start = Clock::now();
		LuaTestReport report;
		report.Project = m_Specification.ProjectData->GetSettings().Name;
		const ScopedTestComponents components(*m_Specification.Types);
		Result<LuaTestList> list = List(m_Specification, options);
		if (!list)
		{
			report.Problem = std::format("cannot load the scripts: {}", list.GetError().Message);
		}
		else if (!list->LoadErrors.empty())
		{
			report.LoadErrors = std::move(list->LoadErrors);
			report.Problem = std::format("{} script errors while loading; no test ran", report.LoadErrors.size());
		}
		else if (list->Tests.empty())
		{
			report.Problem = options.Filter.empty() && options.Tag.empty()
				? "the project declares no test"
				: std::format("no test matches the filter \"{}\" and tag \"{}\"", options.Filter, options.Tag);
		}
		else
		{
			for (const ScriptTestDeclaration& test : list->Tests)
			{
				report.Tests.push_back(RunTest(m_Specification, test, options.VerifyDeterminism));
			}
		}
		report.Seconds = SecondsSince(start);
		return report;
	}
}
