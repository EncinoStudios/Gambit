#include <doctest/doctest.h>

#include "TestSupport.h"
#include "TestUtils/Process.h"

#include "Gambit/Automation/BuiltinCommands.h"
#include "Gambit/Core/DirectoryMount.h"
#include "Gambit/Core/VFS.h"
#include "Gambit/Core/Version.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/Reflection/TypeRegistry.h"
#include "Gambit/Serialization/Json.h"
#include "Gambit/Serialization/SceneSerializer.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// These tests run the real `gambit` binary (GB_TEST_GAMBIT_EXE, built by the same CMake run) the way a person or an
// agent would: one process per command, the project on disk the only thing that connects them.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	struct Run
	{
		ProcessResult Process;

		[[nodiscard]] int ExitCode() const { return Process.ExitCode; }

		[[nodiscard]] Json AsJson() const
		{
			INFO("stdout: ", Process.Output, "\nstderr: ", Process.Errors);
			const Result<Json> parsed = ParseJson(Process.Output);
			REQUIRE(parsed.HasValue());
			return *parsed;
		}

		// The "data" of a --json result that must have succeeded.
		[[nodiscard]] Json Data() const
		{
			const Json document = AsJson();
			REQUIRE(document.at("ok") == true);
			return document.at("data");
		}
	};

	class Tool
	{
	public:
		ScopedTempDirectory Directory;

		[[nodiscard]] std::filesystem::path ProjectDirectory() const { return Directory.GetPath() / "Tetris"; }

		// Runs the binary; the project is passed unless the arguments say otherwise.
		[[nodiscard]] Run Execute(
			std::vector<std::string> arguments, const std::filesystem::path& workingDirectory = {},
			std::string input = {}) const
		{
			ProcessOptions options;
			options.WorkingDirectory = workingDirectory;
			options.Input = std::move(input);
			Run run{ RunProcess(GB_TEST_GAMBIT_EXE, arguments, options) };
			INFO("command: gambit ", arguments.empty() ? std::string() : arguments.front(), " ...");
			INFO("start error: ", run.Process.StartError);
			REQUIRE(run.Process.Started);
			CHECK_FALSE(run.Process.TimedOut);
			INFO("wait error: ", run.Process.WaitError);
			REQUIRE(run.Process.WaitError.empty()); // else ExitCode means nothing
			return run;
		}

		// Runs a command on the project that must succeed, with --json; returns its data.
		Json Call(std::vector<std::string> arguments) const
		{
			arguments.insert(arguments.end(), { "--project", ProjectDirectory().generic_string(), "--json" });
			const Run run = Execute(std::move(arguments));
			INFO("stderr: ", run.Process.Errors);
			REQUIRE(run.ExitCode() == 0);
			return run.Data();
		}
	};

	struct Loaded
	{
		TypeRegistry Types;
		Scope<World> Scene;
		SceneMetadata Metadata;
	};

	// Loads a scene file of the project with the engine, to check what the binary wrote.
	void LoadScene(Loaded& loaded, const std::filesystem::path& projectDirectory, const std::string& scenePath)
	{
		RegisterEngineTypes(loaded.Types);
		loaded.Scene = CreateScope<World>(loaded.Types);
		VFS vfs;
		REQUIRE(vfs.Mount("", CreateRef<DirectoryMount>(projectDirectory)).HasValue());
		LoadReport report;
		Result<SceneMetadata> metadata = SceneSerializer::Load(*loaded.Scene, vfs, scenePath, report);
		INFO((metadata.HasValue() ? std::string() : metadata.GetError().Message));
		REQUIRE(metadata.HasValue());
		CHECK(report.IsEmpty());
		loaded.Metadata = std::move(*metadata);
	}
}

TEST_CASE(
	"CLI: the gambit binary builds a project over several runs and the files reload" * doctest::test_suite("slow"))
{
	const Tool gambit;
	const std::string project = gambit.ProjectDirectory().generic_string();

	const Run version = gambit.Execute({ "--version" });
	CHECK(version.ExitCode() == 0);
	CHECK(version.Process.Output == std::string("gambit ") + std::string(VersionString) + "\n");

	// Create the project; its start scene is the first scene.
	const Run created = gambit.Execute({ "project", "new", "--directory", project, "--name", "Tetris", "--json" });
	REQUIRE(created.ExitCode() == 0);
	CHECK(created.Data().at("startScene") == "Scenes/Main.gscene");
	CHECK(std::filesystem::exists(gambit.ProjectDirectory() / "Tetris.gproject"));

	// A second scene with a name and a seed; it is saved when the command ends.
	const Json level = gambit.Call({ "scene", "new", "--path", "Scenes/Level1.gscene", "--name", "Level 1", "--seed",
	                                 "7", "--template", "Empty" });
	CHECK(level.at("name") == "Level 1");
	CHECK(std::filesystem::exists(gambit.ProjectDirectory() / "Scenes" / "Level1.gscene"));

	// Entities, one run each.
	const Json player = gambit.Call({ "entity", "create", "--scene", "Scenes/Level1.gscene", "--name", "Player",
	                                  "--components", R"({"Transform": {"Translation": [0, 1, 0]}})" });
	const Json hat =
		gambit.Call({ "entity", "create", "--scene", "Scenes/Level1.gscene", "--name", "Hat", "--parent", "Player" });
	CHECK(hat.at("parent") == player.at("uuid"));
	gambit.Call({ "entity", "create", "--scene", "Scenes/Level1.gscene", "--name", "Floor" });
	gambit.Call({ "component", "add", "--scene", "Scenes/Level1.gscene", "--entity", "Hat", "--component", "Transform",
	              "--values", R"({"Translation": [0, 0.5, 0]})" });

	// A later process sees what the earlier ones saved.
	const Json tree = gambit.Call({ "entity", "list", "--scene", "Scenes/Level1.gscene", "--layout", "tree" });
	REQUIRE(tree.at("roots").size() == 2);
	CHECK(tree.at("roots")[0].at("name") == "Player");
	CHECK(tree.at("roots")[0].at("children")[0].at("name") == "Hat");
	CHECK(tree.at("roots")[1].at("name") == "Floor");
	const Json hatData = gambit.Call({ "entity", "get", "--scene", "Scenes/Level1.gscene", "--entity", "Hat" });
	CHECK(hatData.at("components").at("Transform").at("Translation") == Json::parse("[0.0, 0.5, 0.0]"));

	// The engine reads the same files: the hierarchy, the seed and the values.
	Loaded level1;
	LoadScene(level1, gambit.ProjectDirectory(), "Scenes/Level1.gscene");
	CHECK(level1.Metadata.Name == "Level 1");
	CHECK(level1.Scene->GetSeed() == 7);
	CHECK(level1.Scene->GetEntityCount() == 3);
	const Entity loadedHat = level1.Scene->TryGetEntity(*UUID::Parse(hat.at("uuid").get<std::string>()));
	REQUIRE(loadedHat.IsValid());
	CHECK(loadedHat.GetName() == "Hat");
	CHECK(level1.Scene->GetParent(loadedHat).GetName() == "Player");
	CHECK(loadedHat.GetComponent<TransformComponent>().Translation == glm::vec3(0.0f, 0.5f, 0.0f));
	Loaded main;
	LoadScene(main, gambit.ProjectDirectory(), "Scenes/Main.gscene");
	CHECK(main.Scene->GetEntityCount() == 3); // as it was made: the other scene was left alone

	// Edit, undo is per process (nothing to undo in a new one), destroy.
	gambit.Call({ "component", "set", "--scene", "Scenes/Level1.gscene", "--entity", "Hat", "--component", "Transform",
	              "--values", R"({"Translation": [0, 2, 0]})" });
	const Run undo = gambit.Execute({ "undo", "--project", project, "--scene", "Scenes/Level1.gscene", "--json" });
	CHECK(undo.ExitCode() == 1);
	CHECK(undo.AsJson().at("error").at("code") == "conflict");
	const Json destroyed =
		gambit.Call({ "entity", "destroy", "--scene", "Scenes/Level1.gscene", "--entity", "Player" });
	CHECK(destroyed.at("entityCount") == 2); // Player and Hat
	Loaded after;
	LoadScene(after, gambit.ProjectDirectory(), "Scenes/Level1.gscene");
	CHECK(after.Scene->GetEntityCount() == 1);
}

TEST_CASE(
	"CLI: the gambit binary reports usage errors, failures and unknown projects with exit codes"
	* doctest::test_suite("slow"))
{
	const Tool gambit;
	const std::string project = gambit.ProjectDirectory().generic_string();
	REQUIRE(
		gambit.Execute({ "project", "new", "--directory", project, "--name", "Tetris", "--template", "Empty" })
			.ExitCode()
		== 0);

	const Run unknownCommand = gambit.Execute({ "frobnicate" });
	CHECK(unknownCommand.ExitCode() == 2);
	CHECK(unknownCommand.Process.Output.empty());
	CHECK(unknownCommand.Process.Errors.find("unknown command 'frobnicate'") != std::string::npos);

	const Run noArguments = gambit.Execute({});
	CHECK(noArguments.ExitCode() == 2);
	CHECK(noArguments.Process.Errors.find("Usage: gambit") != std::string::npos);

	const Run badOption = gambit.Execute({ "entity", "create", "--nme", "x", "--project", project });
	CHECK(badOption.ExitCode() == 2);
	CHECK(badOption.Process.Errors.find("did you mean --name?") != std::string::npos);

	const Run failed = gambit.Execute({ "entity", "destroy", "--entity", "Nobody", "--project", project });
	CHECK(failed.ExitCode() == 1);
	CHECK(failed.Process.Errors.find("there is no entity named 'Nobody'") != std::string::npos);

	const Run noProject =
		gambit.Execute({ "entity", "list", "--project", (gambit.Directory.GetPath() / "Missing").generic_string() });
	CHECK(noProject.ExitCode() == 1);
	CHECK(noProject.Process.Errors.find("cannot open the project") != std::string::npos);

	// Without --project the project in the current directory is used; in a directory without one, commands say so.
	const Run inProject = gambit.Execute({ "entity", "create", "--name", "Here", "--json" }, gambit.ProjectDirectory());
	CHECK(inProject.ExitCode() == 0);
	CHECK(inProject.Data().at("name") == "Here");
	const Run listed = gambit.Execute({ "entity", "list", "--json" }, gambit.ProjectDirectory());
	CHECK(listed.Data().at("total") == 1);
	const std::filesystem::path empty = gambit.Directory.GetPath() / "Empty";
	std::filesystem::create_directories(empty);
	const Run nowhere = gambit.Execute({ "entity", "list", "--json" }, empty);
	CHECK(nowhere.ExitCode() == 1);
	CHECK(nowhere.AsJson().at("error").at("code") == "no-project");
	CHECK(
		nowhere.AsJson().at("error").at("message").get<std::string>().find("needs an open project")
		!= std::string::npos);

	// Commands that need no project work anywhere.
	const Run types = gambit.Execute({ "component", "types", "--name", "Transform", "--json" }, empty);
	CHECK(types.ExitCode() == 0);
	CHECK(types.Data().at("components")[0].at("name") == "Transform");
}

TEST_CASE("CLI: gambit batch, sim run and the command list work as processes" * doctest::test_suite("slow"))
{
	const Tool gambit;
	const std::string project = gambit.ProjectDirectory().generic_string();
	REQUIRE(
		gambit.Execute({ "project", "new", "--directory", project, "--name", "Tetris", "--template", "Empty" })
			.ExitCode()
		== 0);

	// A whole scene from standard input, in one process.
	const std::string script =
		R"({"command": "entity.create", "args": {"name": "Rig"}})"
		"\n"
		R"({"command": "entity.create", "args": {"name": "Arm", "parent": "Rig", "components": {"Transform": {"Translation": [1, 0, 0]}}}})"
		"\n"
		R"({"command": "entity.create", "args": {"name": "Hand", "parent": "Arm", "components": {"Transform": {"Translation": [1, 0, 0]}}}})"
		"\n"
		R"({"command": "selection.set", "args": {"entities": ["Hand"]}})"
		"\n"
		R"({"command": "comment.add", "args": {"kind": "Entity", "entity": "Hand", "text": "Needs fingers"}})"
		"\n";
	const Run batch = gambit.Execute({ "batch", "-", "--project", project }, {}, script);
	INFO(batch.Process.Errors);
	CHECK(batch.ExitCode() == 0);
	CHECK(batch.Process.Output.find("5 commands, 0 failed; saved Scenes/Main.gscene\n") != std::string::npos);

	// Simulating is deterministic across processes, and does not change the files.
	const std::string before = ReadTextFile(gambit.ProjectDirectory() / "Scenes" / "Main.gscene");
	const Json first = gambit.Call({ "sim", "run", "--ticks", "120", "--components", "Transform" });
	const Json second = gambit.Call({ "sim", "run", "--ticks", "120" });
	CHECK(first.at("stateHash") == second.at("stateHash"));
	CHECK(first.at("initialHash") == second.at("initialHash"));
	CHECK(first.at("tick") == 120);
	CHECK(first.at("entityCount") == 3);
	CHECK(ReadTextFile(gambit.ProjectDirectory() / "Scenes" / "Main.gscene") == before);

	// Comments are files of the project.
	const Json comments = gambit.Call({ "comment", "list", "--entity", "Hand" });
	CHECK(comments.at("total") == 1);
	CHECK(comments.at("threads")[0].at("text") == "Needs fingers");
	size_t threadFiles = 0;
	for (const auto& item : std::filesystem::directory_iterator(gambit.ProjectDirectory() / "Comments"))
	{
		threadFiles += item.path().extension() == ".json" ? 1 : 0;
	}
	CHECK(threadFiles == 1);

	// The schemas of the commands, for tools that build on them.
	const Run commands = gambit.Execute({ "commands", "--json" });
	CHECK(commands.ExitCode() == 0);
	CommandRegistry registry;
	RegisterBuiltinCommands(registry);
	CHECK(commands.AsJson().at("commands").size() == registry.GetCount());
	const Run help = gambit.Execute({ "help", "entity", "create" });
	CHECK(help.ExitCode() == 0);
	CHECK(help.Process.Output.find("Usage: gambit entity create") != std::string::npos);

	// A failing batch exits with 1 and saves nothing.
	const Run failing = gambit.Execute(
		{ "batch", "-", "--project", project }, {},
		R"({"command": "entity.create", "args": {"name": "Lost"}})"
		"\n"
		R"({"command": "entity.destroy", "args": {"entity": "Nobody"}})"
		"\n");
	CHECK(failing.ExitCode() == 1);
	CHECK(ReadTextFile(gambit.ProjectDirectory() / "Scenes" / "Main.gscene") == before);
}

TEST_CASE("CLI: scenes with script components round-trip through gambit" * doctest::test_suite("slow"))
{
	const Tool gambit;
	const std::string project = gambit.ProjectDirectory().generic_string();
	REQUIRE(
		gambit.Execute({ "project", "new", "--directory", project, "--name", "Tetris", "--template", "Empty" })
			.ExitCode()
		== 0);
	{
		std::ofstream script(gambit.ProjectDirectory() / "Scripts" / "Spin.lua", std::ios::binary);
		script << "Component('Spin', { Speed = 1.0, Label = 'none' })\n";
		REQUIRE(script.good());
	}

	// Each command is a process of its own: every one reads the schema from the script again.
	gambit.Call({ "entity", "create", "--name", "Wheel", "--components", R"({"Spin": {"Speed": 4}})" });
	gambit.Call(
		{ "component", "set", "--entity", "Wheel", "--component", "Spin", "--values", R"({"Label": "front"})" });
	const Json spin = gambit.Call({ "component", "get", "--entity", "Wheel", "--component", "Spin" });
	CHECK(spin.dump().find("\"Speed\":4.0") != std::string::npos);
	CHECK(spin.dump().find("\"Label\":\"front\"") != std::string::npos);
	const std::string file = ReadTextFile(gambit.ProjectDirectory() / "Scenes" / "Main.gscene");
	CHECK(file.find("\"Spin\"") != std::string::npos);
	CHECK(file.find("\"Label\": \"front\"") != std::string::npos);
}

TEST_CASE("CLI: gambit test runs the project's tests, writes JUnit XML and exits by the outcome")
{
	const Tool tool;
	const std::string project = tool.ProjectDirectory().generic_string();
	REQUIRE(
		tool.Execute({ "project", "new", "--directory", project, "--name", "Tetris", "--template", "Empty" }).ExitCode()
		== 0);
	const std::filesystem::path tests = tool.ProjectDirectory() / "Tests";
	std::filesystem::create_directories(tests);
	const auto write = [&](const char* name, const char* text) {
		std::ofstream stream(tests / name, std::ios::binary);
		stream << text;
		REQUIRE(stream.good());
	};
	write("A.lua", "Test(\"good\", { Run = function(t) t:Tick(1) t:ExpectEq(t.World.Tick, 1) end })\n");

	const Run passed = tool.Execute({ "test", "--project", project, "--verify-determinism" });
	INFO(passed.Process.Output, passed.Process.Errors);
	CHECK(passed.ExitCode() == 0);
	CHECK(passed.Process.Output.starts_with("1 tests: 1 passed, 0 failed, 0 errors, 0 skipped in "));
	CHECK(passed.Process.Errors.empty());

	write("B.lua", "Test(\"bad\", { Run = function(t) error(\"broken\") end })\n");
	const std::filesystem::path junit = tool.Directory.GetPath() / "results.xml";
	const Run failed = tool.Execute({ "test", "--project", project, "--junit", junit.generic_string() });
	CHECK(failed.ExitCode() == 1);
	CHECK(failed.Process.Output.find("ERROR bad: Tests/B.lua:1: broken") != std::string::npos);
	CHECK(failed.Process.Errors.empty());
	std::ifstream stream(junit, std::ios::binary);
	const std::string xml{ std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>() };
	CHECK(xml.find("tests=\"2\" failures=\"0\" errors=\"1\"") != std::string::npos);

	const Run json = tool.Execute({ "test", "--project", project, "--filter=good", "--json" });
	CHECK(json.Data().at("total") == 1);
	CHECK(tool.Execute({ "test", "--project", project, "--filter", "nothing" }).ExitCode() == 1);
	CHECK(tool.Execute({ "test", "--project", project, "--junit" }).ExitCode() == 2);
	CHECK(tool.Execute({ "test", "--project", project, "--nonsense" }).ExitCode() == 2);
	CHECK(tool.Call({ "test", "list" }).at("count") == 2);

	// A name without --filter says what to write instead.
	const Run name = tool.Execute({ "test", "good", "--project", project });
	CHECK(name.ExitCode() == 2);
	CHECK(name.Process.Errors.find("--filter good") != std::string::npos);

	// With --json every failure is JSON too.
	const Run usage = tool.Execute({ "test", "--project", project, "--nonsense", "--json" });
	CHECK(usage.ExitCode() == 2);
	CHECK(Json::parse(usage.Process.Output).at("ok") == false);

	// Neither a missing directory nor a project that does not open leaves CI without a result, or with an old one.
	const auto read = [](const std::filesystem::path& path) {
		std::ifstream file(path, std::ios::binary);
		return std::string{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
	};
	const std::filesystem::path nested = tool.Directory.GetPath() / "reports" / "lua" / "results.xml";
	CHECK(
		tool.Execute({ "test", "--project", project, "--filter=good", "--junit", nested.generic_string() }).ExitCode()
		== 0);
	CHECK(read(nested).find("tests=\"1\" failures=\"0\" errors=\"0\"") != std::string::npos);
	const std::string missing = (tool.Directory.GetPath() / "missing").generic_string();
	CHECK(tool.Execute({ "test", "--project", missing, "--junit", nested.generic_string() }).ExitCode() == 1);
	CHECK(read(nested).find("tests=\"1\" failures=\"0\" errors=\"1\"") != std::string::npos);

	// A report that cannot be written fails the run, which is still reported.
	const Run unwritable = tool.Execute(
		{ "test", "--project", project, "--filter=good", "--junit", tool.Directory.GetPath().generic_string() });
	CHECK(unwritable.ExitCode() == 1);
	CHECK(unwritable.Process.Output.starts_with("1 tests: 1 passed"));
	CHECK(unwritable.Process.Errors.find("cannot write") != std::string::npos);
}

TEST_CASE("CLI: gambit test reads scripts with Windows line ends")
{
	const Tool tool;
	const std::string project = tool.ProjectDirectory().generic_string();
	REQUIRE(
		tool.Execute({ "project", "new", "--directory", project, "--name", "Game", "--template", "Empty" }).ExitCode()
		== 0);
	std::filesystem::create_directories(tool.ProjectDirectory() / "Tests");
	{
		std::ofstream stream(tool.ProjectDirectory() / "Tests" / "A.lua", std::ios::binary);
		stream << "Test(\"bad\", {\r\n\tRun = function(t)\r\n\t\tt:ExpectEq(1, 2)\r\n\tend,\r\n})\r\n";
		REQUIRE(stream.good());
	}
	const Run run = tool.Execute({ "test", "--project", project });
	CHECK(run.ExitCode() == 1);
	CHECK(run.Process.Output.find("Tests/A.lua:3: ") != std::string::npos);
}

TEST_CASE("CLI: gambit api-stubs and api-docs write the script API, the project's components included")
{
	const Tool tool;
	const std::string project = tool.ProjectDirectory().generic_string();
	REQUIRE(
		tool.Execute({ "project", "new", "--directory", project, "--name", "Tetris", "--template", "Empty" }).ExitCode()
		== 0);
	std::filesystem::create_directories(tool.ProjectDirectory() / "Scripts");
	std::ofstream(tool.ProjectDirectory() / "Scripts" / "Block.lua", std::ios::binary)
		<< "Component(\"Block\", { Rows = Int(2) })\n";
	const auto read = [](const std::filesystem::path& path) {
		std::ifstream stream(path, std::ios::binary);
		return std::string{ std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>() };
	};

	const std::filesystem::path out = tool.Directory.GetPath() / "stubs";
	const Run stubs = tool.Execute({ "api-stubs", "--out", out.generic_string(), "--project", project });
	INFO(stubs.Process.Output, stubs.Process.Errors);
	REQUIRE(stubs.ExitCode() == 0);
	CHECK(read(out / "library" / "gambit.lua").starts_with("---@meta\n"));
	CHECK(read(out / "library" / "components.lua").find("---@field Rows integer") != std::string::npos);
	CHECK(read(out / ".luarc.json").find("\"Lua 5.4\"") != std::string::npos);
	const Result<Json> config = ParseJson(read(out / ".luarc.json"));
	REQUIRE(config);
	// What world:Find and Get return may be nil: neither its use nor passing it on is worth a warning.
	CHECK(config->at("diagnostics.disable").at(0) == "need-check-nil");
	CHECK(config->at("type.weakNilCheck") == true);

	std::ofstream(out / ".luarc.json", std::ios::binary) << "{}\n";
	CHECK(tool.Execute({ "api-stubs", "--out", out.generic_string() }).ExitCode() == 0);
	CHECK(read(out / ".luarc.json") == "{}\n");
	CHECK(read(out / "library" / "components.lua").find("BlockComponent") == std::string::npos);

	const std::filesystem::path docs = tool.Directory.GetPath() / "api" / "Lua.md";
	CHECK(tool.Execute({ "api-docs", "--out", docs.generic_string() }).ExitCode() == 0);
	CHECK(read(docs).starts_with("# Lua API reference\n"));
	CHECK(tool.Execute({ "api-docs" }).ExitCode() == 2);
}
