#include "Renderer/VertexCacheTestSupport.h"
#include <doctest/doctest.h>

#include "AutomationFixture.h"

#include <fstream>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	std::filesystem::path WriteNative(AutomationFixture& fixture, std::string_view name, std::string_view text)
	{
		const std::filesystem::path path = fixture.Directory.GetPath() / std::string(name);
		std::filesystem::create_directories(path.parent_path());
		std::ofstream(path, std::ios::binary) << text;
		return path;
	}

	std::string Import(AutomationFixture& fixture, const std::filesystem::path& source, std::string_view target = {})
	{
		Json arguments = Json::object();
		arguments["source"] = source.generic_string();
		if (!target.empty())
		{
			arguments["path"] = std::string(target);
		}
		return fixture.Succeed("asset.import", arguments).at("handle").get<std::string>();
	}
}

TEST_CASE("Automation: asset.import copies a file into the project and registers it")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	const std::filesystem::path csv = WriteNative(fixture, "download/Weapons.csv", "Id,Damage:float\npistol,12.5\n");

	const Json imported = fixture.Succeed(
		"asset.import", J(R"({"source": ")" + csv.generic_string() + R"(", "path": "Data/Weapons.csv"})"));
	CHECK(imported.at("path") == "Data/Weapons.csv");
	CHECK(imported.at("type") == "DataTable");
	CHECK(imported.at("size") == 28);
	CHECK(imported.at("handle").get<std::string>().size() == 18);
	CHECK(ReadTextFile(fixture.GetProjectDirectory() / "Data/Weapons.csv") == "Id,Damage:float\npistol,12.5\n");
	const Json meta = Json::parse(ReadTextFile(fixture.GetProjectDirectory() / "Data/Weapons.csv.meta"));
	CHECK(meta.at("Handle") == imported.at("handle"));
	CHECK(meta.at("Type") == "DataTable");

	// The default place is the Assets folder; import settings go to the .meta file.
	const std::filesystem::path logo = WriteNative(fixture, "download/Logo.png", "not really a png");
	const Json logoImported = fixture.Succeed(
		"asset.import", J(R"({"source": ")" + logo.generic_string() + R"(", "importSettings": {"Srgb": false}})"));
	CHECK(logoImported.at("path") == "Assets/Logo.png");
	CHECK(logoImported.at("type") == "Texture");
	CHECK(
		Json::parse(ReadTextFile(fixture.GetProjectDirectory() / "Assets/Logo.png.meta")).at("ImportSettings")
		== J(R"({"Srgb": false})"));
	const Json info = fixture.Succeed("asset.info", J(R"({"asset": "Assets/Logo.png"})"));
	CHECK(info.at("importSettings") == J(R"({"Srgb": false})"));
}

TEST_CASE("Automation: asset.import refuses what it cannot import")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	const std::filesystem::path csv = WriteNative(fixture, "Weapons.csv", "Id\n");
	const std::string source = csv.generic_string();
	const auto reject = [&](std::string_view extra, CommandErrorCode code) {
		return fixture.Reject("asset.import", J(R"({"source": ")" + source + R"(")" + std::string(extra) + "}"), code)
			.Message;
	};

	CHECK(
		reject(R"(, "path": "Data/Notes.txt")", CommandErrorCode::InvalidArguments)
			.find("is not a kind of file the engine imports")
		!= std::string::npos);
	CHECK(
		reject(R"(, "path": "Elsewhere/Weapons.csv")", CommandErrorCode::InvalidArguments)
			.find("outside the asset directories")
		!= std::string::npos);
	CHECK(
		reject(R"(, "path": "../Weapons.csv")", CommandErrorCode::InvalidArguments).find("not a valid project path")
		!= std::string::npos);
	fixture.Succeed("asset.import", J(R"({"source": ")" + source + R"(", "path": "Data/Weapons.csv"})"));
	CHECK(
		reject(R"(, "path": "Data/Weapons.csv")", CommandErrorCode::AlreadyExists).find("pass overwrite")
		!= std::string::npos);
	fixture.Reject(
		"asset.import", J(R"({"source": ")" + (fixture.Directory.GetPath() / "missing.csv").generic_string() + R"("})"),
		CommandErrorCode::NotFound);
	fixture.Reject("asset.import", J(R"({"path": "Data/X.csv"})"), CommandErrorCode::InvalidArguments);
}

TEST_CASE("Automation: asset.import --overwrite replaces the content and keeps the handle")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	const std::filesystem::path first = WriteNative(fixture, "v1/Weapons.csv", "Id,Damage:float\npistol,12.5\n");
	const std::string handle = Import(fixture, first, "Data/Weapons.csv");
	CHECK(fixture.Succeed("data.get", J(R"({"table": "Data/Weapons.csv"})")).at("rowCount") == 1); // loaded and cached

	const std::filesystem::path second =
		WriteNative(fixture, "v2/Weapons.csv", "Id,Damage:float\npistol,14.0\nrifle,30.0\n");
	const Json replaced = fixture.Succeed(
		"asset.import",
		J(R"({"source": ")" + second.generic_string() + R"(", "path": "Data/Weapons.csv", "overwrite": true})"));
	CHECK(replaced.at("handle") == handle); // references to the asset stay valid
	CHECK(
		ReadTextFile(fixture.GetProjectDirectory() / "Data/Weapons.csv")
		== "Id,Damage:float\npistol,14.0\nrifle,30.0\n");
	CHECK(Json::parse(ReadTextFile(fixture.GetProjectDirectory() / "Data/Weapons.csv.meta")).at("Handle") == handle);
	CHECK(fixture.Succeed("data.get", J(R"({"table": "Data/Weapons.csv"})")).at("rowCount") == 2); // read again

	// The settings of the .meta file stay unless new ones are given; given ones replace them.
	const std::filesystem::path logo = WriteNative(fixture, "Logo.png", "png");
	fixture.Succeed(
		"asset.import", J(R"({"source": ")" + logo.generic_string() + R"(", "importSettings": {"SRGB": true}})"));
	const auto settings = [&] {
		return Json::parse(ReadTextFile(fixture.GetProjectDirectory() / "Assets/Logo.png.meta")).at("ImportSettings");
	};
	fixture.Succeed("asset.import", J(R"({"source": ")" + logo.generic_string() + R"(", "overwrite": true})"));
	CHECK(settings() == J(R"({"SRGB": true})"));
	const Json changed = fixture.Succeed(
		"asset.import",
		J(R"({"source": ")" + logo.generic_string() + R"(", "overwrite": true, "importSettings": {"SRGB": false}})"));
	CHECK(changed.at("importSettings") == J(R"({"SRGB": false})"));
	CHECK(settings() == J(R"({"SRGB": false})"));
	CHECK(
		fixture.Succeed("asset.info", J(R"({"asset": "Assets/Logo.png"})")).at("importSettings")
		== J(R"({"SRGB": false})"));
}

TEST_CASE("Automation: asset.import --overwrite does not replace open documents with unsaved changes")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	const std::filesystem::path table = WriteNative(fixture, "Weapons.csv", "Id,Damage:float\npistol,12.5\n");
	Import(fixture, table, "Data/Weapons.csv");
	const std::string importArguments =
		R"({"source": ")" + table.generic_string() + R"(", "path": "Data/Weapons.csv", "overwrite": true})";

	// A table with unsaved edits: the import would lose them, or a later save would undo the import.
	fixture.Succeed(
		"data.set", J(R"({"table": "Data/Weapons.csv", "row": "pistol", "column": "Damage", "value": 20})"));
	const CommandResult dirtyTable = fixture.Reject("asset.import", J(importArguments), CommandErrorCode::Conflict);
	CHECK(dirtyTable.Message.find("unsaved changes") != std::string::npos);
	CHECK(
		fixture.Succeed("data.get", J(R"({"table": "Data/Weapons.csv", "row": "pistol", "column": "Damage"})"))
			.at("value")
		== 20.0);

	// Saved, the import goes ahead: the open table is closed, its history dropped, and the file read again.
	fixture.Succeed("scene.save", J(R"({"all": true})"));
	const CommandResult imported = fixture.Run("asset.import", J(importArguments));
	REQUIRE(imported.Ok);
	REQUIRE(imported.Warnings.size() == 1);
	CHECK(imported.Warnings[0].find("was closed") != std::string::npos);
	CHECK_FALSE(fixture.Context.IsTableOpen("Data/Weapons.csv"));
	CHECK(fixture.Context.GetUndoStack().GetUndoHistory().empty());
	CHECK(
		fixture.Succeed("data.get", J(R"({"table": "Data/Weapons.csv", "row": "pistol", "column": "Damage"})"))
			.at("value")
		== 12.5);

	// The same for an open scene.
	fixture.Create("Unsaved");
	const std::filesystem::path scene = WriteNative(
		fixture, "Imported.gscene",
		R"({"Version": 1, "Name": "Imported", "Seed": 3, "Entities": [{"UUID": "0x5", "Components": {"Tag": {"Name": "FromFile"}}}]})");
	const std::string sceneArguments =
		R"({"source": ")" + scene.generic_string() + R"(", "path": "Scenes/Main.gscene", "overwrite": true})";
	fixture.Reject("asset.import", J(sceneArguments), CommandErrorCode::Conflict);
	CHECK(ReadTextFile(fixture.GetProjectDirectory() / "Scenes/Main.gscene").find("FromFile") == std::string::npos);
	REQUIRE(fixture.Context.GetActiveScene() != nullptr);
	CHECK(fixture.Scene().FindEntityByName("Unsaved").IsValid());

	fixture.Succeed("scene.save");
	fixture.Succeed("asset.import", J(sceneArguments));
	CHECK(fixture.Context.FindScene("Scenes/Main.gscene") == nullptr); // closed; the new file is what opens next
	CHECK(fixture.Context.GetUndoStack().GetDirtyDocuments().empty());
	fixture.Succeed("scene.open", J(R"({"path": "Scenes/Main.gscene"})"));
	CHECK(fixture.Scene().FindEntityByName("FromFile").IsValid());
	CHECK_FALSE(fixture.Scene().FindEntityByName("Unsaved").IsValid());
}

TEST_CASE("Automation: an open data table keeps its edits when the asset manager drops or reloads it")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	Import(fixture, WriteNative(fixture, "Weapons.csv", "Id,Damage:float\npistol,12.5\n"), "Data/Weapons.csv");
	fixture.Succeed(
		"data.set", J(R"({"table": "Data/Weapons.csv", "row": "pistol", "column": "Damage", "value": 20})"));

	AssetManager& assets = fixture.Context.GetProject()->GetAssets();
	const AssetHandle handle = assets.GetHandle("Data/Weapons.csv");
	assets.UnloadAsset(handle);
	REQUIRE(assets.ReloadAsset(handle).HasValue()); // a file watcher would do this
	const auto damage = [&] {
		return fixture.Succeed("data.get", J(R"({"table": "Data/Weapons.csv", "row": "pistol", "column": "Damage"})"))
			.at("value");
	};
	CHECK(damage() == 20.0); // the open table, not the reloaded asset

	// Undo and saving work on that table too.
	fixture.Succeed("undo");
	CHECK(damage() == 12.5);
	fixture.Succeed("redo");
	fixture.Succeed("scene.save", J(R"({"all": true})"));
	CHECK(ReadTextFile(fixture.GetProjectDirectory() / "Data/Weapons.csv").find("pistol,20.0") != std::string::npos);
}

TEST_CASE("Automation: asset.list and asset.info describe the assets")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	const std::string weapons = Import(fixture, WriteNative(fixture, "a/Weapons.csv", "Id\n"), "Data/Weapons.csv");
	Import(fixture, WriteNative(fixture, "a/Items.csv", "Id\n"), "Data/Items.csv");
	Import(fixture, WriteNative(fixture, "a/Crate.png", "png"), "Assets/Textures/Crate.png");
	Import(fixture, WriteNative(fixture, "a/Player.lua", "-- script"), "Scripts/Player.lua");

	const Json all = fixture.Succeed("asset.list");
	CHECK(all.at("total") == 5); // and the start scene
	std::vector<std::string> paths;
	for (const Json& asset : all.at("assets"))
	{
		paths.push_back(asset.at("path").get<std::string>());
	}
	CHECK(
		paths
		== std::vector<std::string>{ "Assets/Textures/Crate.png", "Data/Items.csv", "Data/Weapons.csv",
	                                 "Scenes/Main.gscene", "Scripts/Player.lua" });

	const auto count = [&](std::string_view arguments) {
		return fixture.Succeed("asset.list", J(arguments)).at("total").get<size_t>();
	};
	CHECK(count(R"({"type": "DataTable"})") == 2);
	CHECK(count(R"({"type": "Texture"})") == 1);
	CHECK(count(R"({"path": "Data/"})") == 2);
	CHECK(count(R"({"type": "Script", "path": "Data/"})") == 0);
	const Json page = fixture.Succeed("asset.list", J(R"({"limit": 2, "offset": 1})"));
	CHECK(page.at("count") == 2);
	CHECK(page.at("total") == 5);
	CHECK(page.at("assets")[0].at("path") == "Data/Items.csv");
	fixture.Reject("asset.list", J(R"({"type": "Sound"})"), CommandErrorCode::InvalidArguments);

	const Json byPath = fixture.Succeed("asset.info", J(R"({"asset": "Data/Weapons.csv"})"));
	CHECK(byPath.at("handle") == weapons);
	CHECK(byPath.at("type") == "DataTable");
	CHECK(byPath.at("dependencies").empty());
	CHECK(fixture.Succeed("asset.info", J(R"({"asset": ")" + weapons + R"("})")).at("path") == "Data/Weapons.csv");
	fixture.Reject("asset.info", J(R"({"asset": "Data/Nope.csv"})"), CommandErrorCode::NotFound);
	fixture.Reject("asset.info", J(R"({"asset": "0x1234"})"), CommandErrorCode::NotFound);
	fixture.Reject("asset.info", J(R"({"asset": "0xZZ"})"), CommandErrorCode::InvalidArguments);
}

TEST_CASE("Automation: asset.info says what is in a model")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	const auto models = std::filesystem::path(GB_TEST_ASSETS_DIR) / "Models";
	Import(fixture, models / "Rig.glb", "Assets/Rig.glb");
	std::filesystem::copy_file(models / "Rig.ganim", fixture.GetProjectDirectory() / "Assets/Rig.ganim");

	const Json info = fixture.Succeed("asset.info", J(R"({"asset": "Assets/Rig.glb"})"));
	CHECK(info.at("type") == "Model");
	CHECK_FALSE(info.contains("loadError"));
	const Json& content = info.at("content");

	const auto find = [](const Json& list, std::string_view member, std::string_view value) -> const Json& {
		const auto found =
			std::ranges::find_if(list, [&](const Json& entry) { return entry.at(member).get<std::string>() == value; });
		REQUIRE(found != list.end());
		return *found;
	};
	const Json& walk = find(content.at("clips"), "name", "walk");
	CHECK(walk.at("key") == "AnimationClip/walk");
	CHECK(walk.at("duration") == 1.0);
	CHECK(walk.at("tracks").get<size_t>() > 0);
	CHECK(walk.at("problems").empty());
	REQUIRE(walk.at("events").size() == 2);
	CHECK(walk.at("events")[0].at("name") == "FootstepL");

	REQUIRE(content.at("skeletons").size() == 1);
	const Json& skeleton = content.at("skeletons")[0];
	CHECK(skeleton.at("joints").size() == 21);
	CHECK(skeleton.at("joints")[0].at("parent").is_null());
	CHECK(find(skeleton.at("joints"), "name", "Head").at("parent") == "Neck");
	CHECK(skeleton.at("rootMotionJoint") == "Hips");

	const Json& body = find(content.at("meshes"), "key", "Mesh/Body");
	CHECK(body.at("skeleton") == skeleton.at("handle"));
	CHECK(body.at("vertices").get<size_t>() > 0);
	CHECK(body.at("triangles").get<size_t>() > 0);
	// About as tall as a person, standing on the ground.
	CHECK(body.at("bounds").at("min")[1].get<double>() == doctest::Approx(0.0).epsilon(0.1));
	CHECK(content.at("bounds").at("max")[1].get<double>() > 1.5);
	CHECK(content.at("bounds").at("max")[1].get<double>() < 2.5);

	REQUIRE(content.at("animators").size() == 1);
	CHECK(content.at("animators")[0].at("node") == "Armature");
	CHECK(content.at("animators")[0].at("skeleton") == skeleton.at("handle"));
	CHECK(content.at("animators")[0].at("clips").size() == content.at("clips").size());

	// The parts by their own handles: the same, and whose they are.
	const auto part = [&](const Json& entry) {
		Json arguments = Json::object();
		arguments["asset"] = entry.at("handle");
		return fixture.Succeed("asset.info", arguments);
	};
	const Json clip = part(walk);
	CHECK(clip.at("parent") == info.at("handle"));
	CHECK(clip.at("key") == "AnimationClip/walk");
	CHECK(clip.at("content").at("duration") == 1.0);
	CHECK(part(body).at("content").at("bounds") == body.at("bounds"));
	CHECK(part(skeleton).at("content").at("joints") == skeleton.at("joints"));

	CHECK(fixture.Succeed("asset.list", J(R"({"type": "Model"})")).at("total") == 1);
	CHECK(fixture.Succeed("asset.list", J(R"({"type": "AnimationClip"})")).at("total") == content.at("clips").size());

	// A file that does not load says why.
	Import(fixture, WriteNative(fixture, "a/Broken.glb", "glTF?"), "Assets/Broken.glb");
	const Json broken = fixture.Succeed("asset.info", J(R"({"asset": "Assets/Broken.glb"})"));
	CHECK_FALSE(broken.contains("content"));
	CHECK_FALSE(broken.at("loadError").get<std::string>().empty());
	CHECK(broken.at("dependencies").empty());
}

TEST_CASE("Automation: prefab.create saves a subtree and prefab.instantiate adds copies")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	const std::string crate = fixture.Create(
		"Crate", J(R"({"components": {"Health": {"Current": 9}, "Transform": {"Translation": [1, 1, 1]}}})"));
	fixture.Create("Lid", J(R"({"parent": "Crate", "components": {"Transform": {"Translation": [0, 1, 0]}}})"));
	fixture.Create("Stage");

	const Json created =
		fixture.Succeed("prefab.create", J(R"({"entity": "Crate", "path": "Assets/Prefabs/Crate.gprefab"})"));
	CHECK(created.at("path") == "Assets/Prefabs/Crate.gprefab");
	CHECK(created.at("name") == "Crate");
	CHECK(created.at("entityCount") == 2);
	const Json file = Json::parse(ReadTextFile(fixture.GetProjectDirectory() / "Assets/Prefabs/Crate.gprefab"));
	CHECK(file.at("Name") == "Crate");
	CHECK(file.at("Entities").size() == 2);
	CHECK(fixture.Succeed("asset.info", J(R"({"asset": "Assets/Prefabs/Crate.gprefab"})")).at("type") == "Prefab");

	// Instances are new entities with new UUIDs that know their prefab.
	Json instance;
	fixture.CheckUndoRedo([&] {
		instance = fixture.Succeed(
			"prefab.instantiate",
			J(R"({"prefab": "Assets/Prefabs/Crate.gprefab", "parent": "Stage", "transform": {"Translation": [5, 0, 0]}})"));
	});
	CHECK(instance.at("name") == "Crate");
	CHECK(instance.at("entityCount") == 2);
	CHECK(instance.at("parent") == fixture.Succeed("entity.get", J(R"({"entity": "Stage"})")).at("uuid"));
	CHECK(instance.at("uuid") != crate);
	const Json instanceData =
		fixture.Succeed("entity.get", J(R"({"entity": ")" + instance.at("uuid").get<std::string>() + R"("})"));
	CHECK(instanceData.at("components").at("Transform").at("Translation") == J("[5.0, 0.0, 0.0]"));
	CHECK(instanceData.at("components").at("Health").at("Current") == 9.0);
	CHECK(instanceData.at("components").contains("PrefabInstance"));
	CHECK(instanceData.at("components").at("PrefabInstance").at("Prefab") == created.at("handle"));
	CHECK(instanceData.at("children").size() == 1);

	// By handle, at a position, as a root.
	const Json second = fixture.Succeed(
		"prefab.instantiate", J(R"({"prefab": ")" + created.at("handle").get<std::string>() + R"(", "index": 0})"));
	CHECK(second.at("index") == 0);
	CHECK(second.at("parent").is_null());

	// The prefab file itself does not change when the scene does.
	fixture.Succeed(
		"component.set", J(R"({"entity": ")" + crate + R"(", "component": "Health", "values": {"Current": 1}})"));
	const Json again = fixture.Succeed("prefab.instantiate", J(R"({"prefab": "Assets/Prefabs/Crate.gprefab"})"));
	CHECK(
		fixture
			.Succeed(
				"component.get",
				J(R"({"entity": ")" + again.at("uuid").get<std::string>() + R"(", "component": "Health"})"))
			.at("values")
			.at("Current")
		== 9.0);
}

TEST_CASE("Automation: prefab commands explain their refusals")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	fixture.Create("Crate");
	const Json created =
		fixture.Succeed("prefab.create", J(R"({"entity": "Crate", "path": "Assets/Crate.gprefab", "name": "Box"})"));
	CHECK(created.at("name") == "Box");
	const auto prefabFile = [&] {
		return Json::parse(ReadTextFile(fixture.GetProjectDirectory() / "Assets/Crate.gprefab"));
	};
	CHECK(prefabFile().at("Name") == "Box");
	CHECK(prefabFile().at("Entities").size() == 1);
	CHECK(
		fixture.Succeed("asset.info", J(R"({"asset": "Assets/Crate.gprefab"})")).at("path") == "Assets/Crate.gprefab");

	fixture.Reject(
		"prefab.create", J(R"({"entity": "Crate", "path": "Assets/Crate.gprefab"})"), CommandErrorCode::AlreadyExists);
	CHECK(prefabFile().at("Name") == "Box");
	// Overwriting writes the subtree as it is now, under the same handle.
	fixture.Create("Lid", J(R"({"parent": "Crate"})"));
	const Json replaced = fixture.Succeed(
		"prefab.create", J(R"({"entity": "Crate", "path": "Assets/Crate.gprefab", "overwrite": true})"));
	CHECK(replaced.at("handle") == created.at("handle"));
	CHECK(replaced.at("entityCount") == 2);
	CHECK(prefabFile().at("Name") == "Crate"); // the entity's name, as no other was given
	CHECK(prefabFile().at("Entities").size() == 2);
	const Json instance = fixture.Succeed("prefab.instantiate", J(R"({"prefab": "Assets/Crate.gprefab"})"));
	CHECK(instance.at("entityCount") == 2); // the asset was read again
	fixture.Succeed("undo");
	fixture.Reject(
		"prefab.create", J(R"({"entity": "Crate", "path": "Assets/Crate.scene"})"), CommandErrorCode::InvalidArguments);
	fixture.Reject(
		"prefab.create", J(R"({"entity": "Nobody", "path": "Assets/X.gprefab"})"), CommandErrorCode::NotFound);

	const uint64_t before = fixture.Hash();
	fixture.Reject("prefab.instantiate", J(R"({"prefab": "Assets/Nope.gprefab"})"), CommandErrorCode::NotFound);
	const CommandResult wrongType = fixture.Reject(
		"prefab.instantiate", J(R"({"prefab": "Scenes/Main.gscene"})"), CommandErrorCode::InvalidArguments);
	CHECK(wrongType.Message == "'Scenes/Main.gscene' is a Scene, not a prefab or model");
	fixture.Reject(
		"prefab.instantiate", J(R"({"prefab": "Assets/Crate.gprefab", "parent": "Nobody"})"),
		CommandErrorCode::NotFound);
	fixture.Reject(
		"prefab.instantiate", J(R"({"prefab": "Assets/Crate.gprefab", "transform": {"Translation": "x"}})"),
		CommandErrorCode::InvalidArguments);
	fixture.Reject(
		"prefab.instantiate", J(R"({"prefab": "Assets/Crate.gprefab", "transform": {"Bogus": 1}})"),
		CommandErrorCode::InvalidArguments);
	CHECK(fixture.Hash() == before);
}

TEST_CASE("Automation: prefab.instantiate adds a model with its animator")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	const std::filesystem::path models = std::filesystem::path(GB_TEST_ASSETS_DIR) / "Models";
	Import(fixture, models / "Rig.glb", "Assets/Rig.glb");

	Json instance;
	fixture.CheckUndoRedo([&] {
		instance = fixture.Succeed(
			"prefab.instantiate", J(R"({"prefab": "Assets/Rig.glb", "transform": {"Translation": [2, 0, 0]}})"));
	});
	CHECK(instance.at("name") == "Rig");
	CHECK(instance.at("entityCount") == 6);
	const Json armature = fixture.Succeed("entity.get", J(R"({"entity": "Armature"})"));
	CHECK(armature.at("components").at("Animator").at("Clips").size() == 5);
	const Json body = fixture.Succeed("entity.get", J(R"({"entity": "Body"})"));
	CHECK(body.at("components").at("SkinnedMesh").at("Animator") == armature.at("uuid"));
}

TEST_CASE("Automation: asset.info lists the colliders, lights and cameras of a model (D-142)")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	const auto models = std::filesystem::path(GB_TEST_ASSETS_DIR) / "Models";
	Import(fixture, models / "Shapes.glb", "Assets/Shapes.glb");
	const auto content = [&fixture] {
		return fixture.Succeed("asset.info", J(R"({"asset": "Assets/Shapes.glb"})")).at("content");
	};
	CHECK(content().at("lights").empty());
	CHECK(content().at("cameras").empty());
	CHECK(content().at("colliders").empty());

	Json arguments = J(R"({"path": "Assets/Shapes.glb", "overwrite": true,
		"importSettings": {"ImportLights": true, "ImportCameras": true}})");
	arguments["source"] = (models / "Shapes.glb").string();
	fixture.Succeed("asset.import", arguments);
	const Json after = content();
	REQUIRE(after.at("lights").size() == 2);
	CHECK(after.at("lights")[0] == J(R"({"node": "Sun", "type": "Directional"})"));
	CHECK(after.at("lights")[1] == J(R"({"node": "Torch", "type": "Spot"})"));
	CHECK(after.at("cameras") == J(R"([{"node": "TopView", "type": "Orthographic"}])"));
}

TEST_CASE("Automation: asset.info says what is in a vertex cache")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	const std::vector<std::byte> file = Tests::MakeTestCache(4, 3, 2.0f);
	const std::filesystem::path source = WriteNative(
		fixture, "download/Flag.gvcache", std::string_view(reinterpret_cast<const char*>(file.data()), file.size()));
	Import(fixture, source, "Assets/Flag.gvcache");
	const Json info = fixture.Succeed("asset.info", J(R"({"asset": "Assets/Flag.gvcache"})"));
	CHECK(info.at("type") == "VertexCache");
	const Json& content = info.at("content");
	CHECK(content.at("vertices") == 4);
	CHECK(content.at("frames") == 3);
	CHECK(content.at("frameRate") == 2.0);
	CHECK(content.at("duration") == 1.5);
	CHECK(content.at("bounds") == J(R"({"min": [0.0, 0.0, 0.0], "max": [3.0, 2.0, 0.0]})"));
}
