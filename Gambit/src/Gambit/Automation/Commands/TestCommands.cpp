#include "gbpch.h"

#include "Gambit/Automation/BuiltinCommands.h"
#include "Gambit/Automation/Commands/CommandSupport.h"
#include "Gambit/Automation/ProjectTests.h"
#include "Gambit/Core/Utf8.h"

namespace Gambit::Commands
{
	namespace
	{
		using namespace CommandSupport;

		LuaTestOptions ReadOptions(const Json& arguments)
		{
			LuaTestOptions options;
			options.Filter = TryGetString(arguments, "filter").value_or(std::string());
			options.Tag = TryGetString(arguments, "tag").value_or(std::string());
			return options;
		}

		CommandResult TestList(EditorContext& context, const Json& arguments)
		{
			const LuaTestRunner runner(MakeLuaTestSpecification(context));
			const Result<LuaTestList> list = runner.Discover(ReadOptions(arguments));
			if (!list)
			{
				return Fail(list.GetError());
			}
			if (!list->LoadErrors.empty())
			{
				const LuaTestMessage& first = list->LoadErrors.front();
				return Fail(
					CommandErrorCode::Failed,
					std::format(
						"{} script errors while loading; the first: {}:{}: {}", list->LoadErrors.size(), first.File,
						first.Line, EscapeInvalidUtf8(first.Message)));
			}
			Json tests = Json::array();
			for (const ScriptTestDeclaration& test : list->Tests)
			{
				Json entry = Json::object();
				entry["name"] = test.Name;
				entry["file"] = EscapeInvalidUtf8(test.Location.File);
				entry["line"] = test.Location.Line;
				Json tags = Json::array();
				for (const std::string& tag : test.Tags)
				{
					tags.push_back(EscapeInvalidUtf8(tag));
				}
				entry["tags"] = std::move(tags);
				if (!test.Scene.empty())
				{
					entry["scene"] = EscapeInvalidUtf8(test.Scene);
				}
				entry["timeout"] = test.Timeout.value_or(DefaultLuaTestTimeout);
				if (test.Seed.has_value())
				{
					entry["seed"] = *test.Seed;
				}
				tests.push_back(std::move(entry));
			}
			Json data = Json::object();
			data["count"] = tests.size();
			data["tests"] = std::move(tests);
			return CommandResult::Success(std::move(data), std::format("{} tests", list->Tests.size()));
		}

		CommandResult TestRun(EditorContext& context, const Json& arguments)
		{
			LuaTestOptions options = ReadOptions(arguments);
			options.VerifyDeterminism = GetBool(arguments, "verifyDeterminism", false);
			const LuaTestRunner runner(MakeLuaTestSpecification(context));
			const LuaTestReport report = runner.Run(options);

			Json data = ToJson(report);
			if (GetBool(arguments, "junit", false))
			{
				data["junit"] = ToJUnitXml(report);
			}
			const std::string summary = FormatSummary(report);
			if (report.Succeeded())
			{
				return CommandResult::Success(std::move(data), summary);
			}
			// A failed run keeps its data: what failed and where is what the caller needs.
			const bool noTest = report.Tests.empty() && report.LoadErrors.empty();
			CommandResult result =
				CommandResult::Failure(noTest ? CommandErrorCode::NotFound : CommandErrorCode::Failed, summary);
			result.Data = std::move(data);
			return result;
		}
	}

	void RegisterTestCommands(CommandRegistry& registry)
	{
		const auto filterArg = [] {
			return StringArg("filter", "Only tests whose name contains this text (case matters)");
		};
		const auto tagArg = [] { return StringArg("tag", "Only tests with this tag"); };
		RegisterOrDie(
			registry,
			CommandInfo{
				.Name = "test.list",
				.Summary = "List the Lua tests of the project",
				.Arguments = { filterArg(), tagArg() },
				.ResultDescription = "{ count, tests: [{ name, file, line, tags, scene?, timeout, seed? }] }",
				.Flags = CommandFlags::RequiresProject,
			},
			TestList);
		RegisterOrDie(
			registry,
			CommandInfo{
				.Name = "test.run",
				.Summary = "Run the Lua tests of the project headless",
				.Description =
					"Runs every matching test (Test in Scripts/ and Tests/) in a fresh Lua state and world. The "
					"command "
					"fails when a test fails or raises an error, when a script does not load and when no test matches; "
					"the result data says what happened either way.",
				.Arguments = { filterArg(), tagArg(),
		                       BooleanArg(
								   "verifyDeterminism",
								   "Run every test twice and compare the state hash after every tick")
		                           .WithDefault(false),
		                       BooleanArg("junit", "Also return the results as a JUnit XML document (data.junit)")
		                           .WithDefault(false) },
				.ResultDescription =
					"{ total, passed, failed, errors, skipped, unchecked (passed without an expectation), "
					"durationSeconds, problem?, loadErrors, tests: [{ name, file, line, status, seed, ticks, "
					"expectations, durationSeconds, messages: [{ kind, file, line, message, tick, traceback? }], "
					"droppedMessages?, log, skipReason? }], junit? }",
				.Flags = CommandFlags::RequiresProject,
			},
			TestRun);
	}
}
