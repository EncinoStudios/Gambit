#include <doctest/doctest.h>

#include "AutomationFixture.h"

#include <filesystem>
#include <fstream>
#include <string>

// Projects with scripts in the hosts: components are registered when the project opens and simulations run the scripts.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr const char* SpinScript = R"lua(
Component("Spin", { Speed = 2.0, Turns = Int(0) })
System("Spin", {
	OnUpdate = function(world, dt)
		for entity, transform, spin in world:Query("Transform", "Spin") do
			transform.Translation.x = transform.Translation.x + spin.Speed * dt
			spin.Turns = spin.Turns + 1
		end
	end,
})
)lua";

	void WriteProjectFile(AutomationFixture& fixture, std::string_view path, std::string_view text)
	{
		const std::filesystem::path file = fixture.GetProjectDirectory() / std::string(path);
		std::filesystem::create_directories(file.parent_path());
		std::ofstream stream(file, std::ios::binary);
		stream << text;
		REQUIRE(stream.good());
	}

	void Reopen(AutomationFixture& fixture)
	{
		const Result<void> opened = fixture.Context.OpenProject(fixture.GetProjectDirectory());
		REQUIRE_MESSAGE(opened.HasValue(), (opened ? "" : opened.GetError().Message));
		LoadReport report;
		Result<SceneDocument*> scene = fixture.Context.LoadScene("Scenes/Main.gscene", report);
		REQUIRE(scene.HasValue());
		CHECK(report.IsEmpty());
		REQUIRE(fixture.Context.SetActiveScene("Scenes/Main.gscene").HasValue());
	}

	// A project with the Spin script and an entity "Wheel" that has the component, saved.
	void CreateSpinProject(AutomationFixture& fixture)
	{
		fixture.CreateProject();
		WriteProjectFile(fixture, "Scripts/Spin.lua", SpinScript);
		Reopen(fixture);
		fixture.Create("Wheel", J(R"({"components": {"Transform": {}, "Spin": {"Speed": 3}}})"));
		fixture.Succeed("scene.save");
	}
}

TEST_CASE("Automation: opening a project registers its script components, closing it unregisters them")
{
	AutomationFixture fixture;
	CreateSpinProject(fixture);
	CHECK(fixture.Context.GetScriptComponents() == std::vector<std::string>{ "Spin" });
	CHECK(fixture.Context.GetScriptErrors().empty());
	CHECK(fixture.Succeed("project.info").at("scriptComponents") == J(R"(["Spin"])"));
	CHECK(fixture.Succeed("project.info").at("scriptErrors") == Json::array());

	fixture.Context.CloseProject();
	CHECK(fixture.Types.FindComponent("Spin") == nullptr);
	CHECK(fixture.Context.GetScriptComponents().empty());

	// The data of the script component round-trips through load, change and save.
	Reopen(fixture);
	fixture.Succeed("component.set", J(R"({"entity": "Wheel", "component": "Spin", "values": {"Turns": 5}})"));
	fixture.Succeed("scene.save");
	Reopen(fixture);
	const Json spin = fixture.Succeed("component.get", J(R"({"entity": "Wheel", "component": "Spin"})"));
	CHECK(spin.dump().find("\"Speed\":3.0") != std::string::npos);
	CHECK(spin.dump().find("\"Turns\":5") != std::string::npos);
}

TEST_CASE("Automation: sim.run runs the project's scripts deterministically")
{
	AutomationFixture fixture;
	CreateSpinProject(fixture);
	const Json first = fixture.Succeed("sim.run", J(R"({"ticks": 60, "components": ["Spin", "Transform"]})"));
	const Json second = fixture.Succeed("sim.run", J(R"({"ticks": 60})"));
	CHECK(first.at("stateHash") == second.at("stateHash"));
	CHECK(first.at("initialHash") != first.at("stateHash"));
	CHECK(first.at("scriptErrors") == Json::array());
	CHECK(first.at("loadedScenes") == Json::array());
	CHECK(first.dump().find("\"Turns\":60") != std::string::npos);

	// The scene file as it is on disk starts exactly like the open scene.
	Result<Scope<World>> fromFile = fixture.Context.CreateSimulationWorldFromFile("Scenes/Main.gscene");
	Result<Scope<World>> fromDocument = fixture.Context.CreateSimulationWorld(fixture.Scene());
	REQUIRE(fromFile.HasValue());
	REQUIRE(fromDocument.HasValue());
	for (int tick = 0; tick < 10; ++tick)
	{
		(*fromFile)->Tick(TimeStep(1.0f / 60.0f));
		(*fromDocument)->Tick(TimeStep(1.0f / 60.0f));
	}
	CHECK((*fromFile)->ComputeStateHash() == (*fromDocument)->ComputeStateHash());
	CHECK_FALSE(fixture.Context.CreateSimulationWorldFromFile("Scenes/No.gscene").HasValue());
}

TEST_CASE("Automation: sim.run reports script errors and scene switches")
{
	AutomationFixture fixture;
	CreateSpinProject(fixture);
	WriteProjectFile(fixture, "Scripts/Break.lua", R"lua(
System("Break", {
	OnUpdate = function(world, dt)
		if world.Tick == 2 then error("broken on purpose") end
		if world.Tick == 3 then world:LoadScene("Scenes/Main.gscene") end
	end,
})
System("Later", {
	Order = 1,
	OnUpdate = function(world, dt)
		if world.Tick == 3 then world:LoadScene("Scenes/Main.gscene") end
	end,
})
)lua");
	const CommandResult result = fixture.Run("sim.run", J(R"({"ticks": 5})"));
	REQUIRE(result.Ok);
	const Json& errors = result.Data.at("scriptErrors");
	REQUIRE(errors.size() == 1);
	CHECK(errors[0].at("file") == "Scripts/Break.lua");
	CHECK(errors[0].at("line") == 4);
	CHECK(errors[0].at("context") == "Break.OnUpdate");
	CHECK(errors[0].at("tick") == 2);
	CHECK(result.Data.at("loadedScenes") == J(R"(["Scenes/Main.gscene"])"));
	CHECK(result.Message.find("1 script errors") != std::string::npos);
}

TEST_CASE("Automation: a script that fails to load is reported, and a simulation does not start")
{
	AutomationFixture fixture;
	CreateSpinProject(fixture);
	WriteProjectFile(fixture, "Scripts/Bad.lua", "Component('Ok', {})\nthis is not Lua\n");
	Reopen(fixture);

	// The project opens; what could be declared is registered.
	REQUIRE(fixture.Context.GetScriptErrors().size() == 1);
	CHECK(fixture.Context.GetScriptErrors()[0].File == "Scripts/Bad.lua");
	CHECK(fixture.Types.FindComponent("Spin") != nullptr);
	CHECK(fixture.Succeed("project.info").at("scriptErrors")[0].at("line") == 2);

	const CommandResult run = fixture.Reject("sim.run", J(R"({"ticks": 1})"), CommandErrorCode::Failed);
	CHECK(run.Message.find("scripts failed to load") != std::string::npos);
}

TEST_CASE("Automation: sim.run warns about data that its scenes and prefabs lack")
{
	AutomationFixture fixture;
	CreateSpinProject(fixture);
	const std::string half = R"({ "Version": 1, "Name": "Half", "Entities": [ { "UUID": "0x00000000000000AA",
	"Components": { "Tag": { "Name": "Half" }, "Gone": { "A": 1 } } } ] })";
	WriteProjectFile(fixture, "Scenes/Half.gscene", half);
	WriteProjectFile(fixture, "Scenes/Later.gscene", half);
	WriteProjectFile(fixture, "Assets/Half.gprefab", half);
	WriteProjectFile(fixture, "Scripts/Loads.lua", R"lua(
System("Loads", { OnUpdate = function(world, dt)
	if world.Tick <= 2 then world:Instantiate("Assets/Half.gprefab") end
	if world.Tick == 3 then world:LoadScene("Scenes/Later.gscene") end
end })
)lua");
	Reopen(fixture);
	CHECK(fixture.Run("sim.run", J(R"({"ticks": 0})")).Warnings.empty());
	const std::vector<std::string> loaded = {
		"Assets/Half.gprefab/Entities/0/Components/Gone: unknown component, ignored",
		"Scenes/Later.gscene/Entities/0/Components/Gone: unknown component, ignored",
	};
	const CommandResult result = fixture.Run("sim.run", J(R"({"ticks": 5})"));
	REQUIRE(result.Ok);
	CHECK(result.Warnings == loaded);

	// The scene that is simulated, too: the command says it, whether or not the host said it when the scene opened.
	fixture.Succeed("scene.open", J(R"({"path": "Scenes/Half.gscene"})"));
	const CommandResult start = fixture.Run("sim.run", J(R"({"ticks": 1})"));
	REQUIRE(start.Ok);
	CHECK(
		start.Warnings
		== std::vector<std::string>{ "Scenes/Half.gscene/Entities/0/Components/Gone: unknown component, ignored",
	                                 loaded[0] });
}

TEST_CASE("Automation: a simulation loads a scene as it was saved last")
{
	AutomationFixture fixture;
	CreateSpinProject(fixture);
	WriteProjectFile(fixture, "Scripts/Loads.lua", R"lua(
System("Loads", { OnUpdate = function(world, dt)
	if world.Tick == 1 then world:LoadScene("Scenes/Main.gscene") end
end })
)lua");
	Reopen(fixture);
	const Json before = fixture.Succeed("sim.run", J(R"({"ticks": 2})"));
	fixture.Create("Added");
	fixture.Succeed("scene.save");
	const Json after = fixture.Succeed("sim.run", J(R"({"ticks": 2})"));
	CHECK(after.at("entityCount").get<int>() == before.at("entityCount").get<int>() + 1);
}
