#include <doctest/doctest.h>

#include "Automation/AutomationFixture.h"
#include "TestSupport.h"

#include "Gambit/Core/FileSystem.h"
#include "Gambit/Renderer/VertexCache.h"

#include <array>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	std::filesystem::path FeatureTestCloth()
	{
		return std::filesystem::path(GB_TEST_SOURCE_DIR) / "../../Projects/FeatureTest/Assets/Cloth";
	}

	struct ClothFixture : AutomationFixture
	{
		ClothFixture() { CreateProject(); }

		void Import(std::string_view name)
		{
			Succeed(
				"asset.import",
				{ { "source", (FeatureTestCloth() / name).generic_string() },
			      { "path", "Assets/" + std::string(name) } });
		}

		[[nodiscard]] std::filesystem::path File(std::string_view path) const { return GetProjectDirectory() / path; }
	};

	// How the flag and the cape of Projects/FeatureTest were made: `gambit cloth.bake` takes the same arguments
	// (--pin-boxes and --colliders as JSON).
	Json FlagArguments()
	{
		return J(R"({"mesh": "Assets/Flag.gltf", "path": "Assets/Flag.gvcache", "frames": 60,
			"wind": [9, 0, 0.8], "gust": 0.5, "seed": 3, "bendStiffness": 0.6, "drag": 3,
			"pinBoxes": [{"min": [-0.01, -2, -1], "max": [0.01, 1, 1]}]})");
	}

	Json CapeArguments()
	{
		return J(R"({"mesh": "Assets/Cape.gltf", "path": "Assets/Cape.gvcache", "frames": 60,
			"wind": [0, 0.2, -2.5], "gust": 0.5, "seed": 7, "bendStiffness": 0.5, "pinAbove": 1.44,
			"thickness": 0.02,
			"colliders": [
				{"shape": "capsule", "position": [0, 1.0, 0], "radius": 0.15, "height": 0.8, "keys": [
					{"time": 0, "position": [0, 1.0, 0]}, {"time": 0.5, "position": [0, 1.0, -0.07]},
					{"time": 1, "position": [0, 1.0, 0]}, {"time": 1.5, "position": [0, 1.0, 0.05]},
					{"time": 2, "position": [0, 1.0, 0]}]},
				{"shape": "plane", "position": [0, 0, 0]}]})");
	}
}

// The files in the repository are the baker's output, so this also says that every compiler and machine computes the
// same cloth. GB_UPDATE_GOLDEN=1 writes them anew.
TEST_CASE("Automation: cloth.bake makes the checked-in flag and cape byte for byte" * doctest::test_suite("slow"))
{
	ClothFixture fixture;
	for (const auto& [name, arguments] :
	     { std::pair(std::string("Flag"), FlagArguments()), std::pair(std::string("Cape"), CapeArguments()) })
	{
		CAPTURE(name);
		fixture.Import(name + ".gltf");
		const Json data = fixture.Succeed("cloth.bake", arguments);
		CHECK(data["vertices"] == 247);
		CHECK(data["frames"] == 60);
		CHECK(data["duration"] == 2.0);
		CHECK(data["largestStretch"].get<double>() < 0.1);
		const Result<Buffer> baked = FileSystem::ReadBinary(fixture.File("Assets/" + name + ".gvcache"));
		REQUIRE(baked.HasValue());
		const std::filesystem::path golden = FeatureTestCloth() / (name + ".gvcache");
		if (IsEnvironmentFlagSet("GB_UPDATE_GOLDEN"))
		{
			REQUIRE(FileSystem::WriteBinary(golden, baked->View()).HasValue());
		}
		const Result<Buffer> checkedIn = FileSystem::ReadBinary(golden);
		REQUIRE(checkedIn.HasValue());
		CHECK(baked->Size() == checkedIn->Size());
		CHECK(std::ranges::equal(baked->View().Bytes(), checkedIn->View().Bytes()));
	}
}

TEST_CASE("Automation: cloth.bake writes a vertex cache of a mesh and replaces it only when asked")
{
	ClothFixture fixture;
	fixture.Import("Flag.gltf");
	const Json arguments = J(R"({"mesh": "Assets/Flag.gltf", "meshName": "Flag", "path": "Assets/Waving.gvcache",
		"frames": 4, "substeps": 2, "warmup": 0, "loop": false, "pinAbove": -0.01,
		"pinColor": {"color": [1, 0, 0]}})");
	// The mesh has no colours.
	Json coloured = arguments;
	CHECK(
		fixture.Reject("cloth.bake", coloured, CommandErrorCode::Failed).Message.find("vertex colours")
		!= std::string::npos);
	Json plain = arguments;
	plain.erase("pinColor");
	const Json data = fixture.Succeed("cloth.bake", plain);
	CHECK(data["vertices"] == 247);
	CHECK(data["particles"] == 247);
	CHECK(data["pinned"] == 19);
	CHECK(data["path"] == "Assets/Waving.gvcache");
	const Json info = fixture.Succeed("asset.info", { { "asset", "Assets/Waving.gvcache" } });
	CHECK(info["handle"] == data["handle"]);
	CHECK(info["content"]["frames"] == 4);

	CHECK(
		fixture.Reject("cloth.bake", plain, CommandErrorCode::AlreadyExists).Message.find("overwrite")
		!= std::string::npos);
	plain["overwrite"] = true;
	plain["frames"] = 6;
	CHECK(fixture.Succeed("cloth.bake", plain)["handle"] == data["handle"]);
	CHECK(fixture.Succeed("asset.info", { { "asset", "Assets/Waving.gvcache" } })["content"]["frames"] == 6);

	// A mesh by its handle.
	const Json model = fixture.Succeed("asset.info", { { "asset", "Assets/Flag.gltf" } });
	plain["mesh"] = model["content"]["meshes"][0]["handle"];
	plain.erase("meshName");
	fixture.Succeed("cloth.bake", plain);
}

TEST_CASE("Automation: cloth.bake warns about cloth that nothing holds")
{
	ClothFixture fixture;
	fixture.Import("Flag.gltf");
	const auto warnings = [&fixture](std::string_view changes) {
		Json arguments = J(R"({"mesh": "Assets/Flag.gltf", "path": "Assets/Loose.gvcache", "frames": 4, "warmup": 0,
			"overwrite": true})");
		arguments.update(J(changes));
		const CommandResult result = fixture.Run("cloth.bake", arguments);
		REQUIRE_MESSAGE(result.Ok, result.Message);
		return result.Warnings;
	};
	CHECK(warnings(R"({"pinAbove": -0.1})").empty());
	const std::vector<std::string> loose = warnings("{}");
	REQUIRE(loose.size() == 1);
	CHECK(loose[0].find("only falls") != std::string::npos);
	// Pins that miss the mesh, as those of a tool in centimetres would, whatever else holds the cloth.
	const std::vector<std::string> missed =
		warnings(R"({"pinAbove": 150, "colliders": [{"shape": "plane", "position": [0, -5, 0]}]})");
	REQUIRE(missed.size() == 1);
	CHECK(missed[0].find("no vertex is where the pins are") != std::string::npos);
}

TEST_CASE("Automation: cloth.bake refuses arguments it cannot use and writes nothing then")
{
	ClothFixture fixture;
	fixture.Import("Flag.gltf");
	const auto reject = [&fixture](std::string_view changes, CommandErrorCode code, std::string_view expected) {
		Json arguments = J(R"({"mesh": "Assets/Flag.gltf", "path": "Assets/Flag.gvcache", "frames": 4})");
		arguments.update(J(changes));
		const CommandResult result = fixture.Reject("cloth.bake", arguments, code);
		CAPTURE(result.Message);
		CHECK(result.Message.find(expected) != std::string::npos);
	};
	using enum CommandErrorCode;
	reject(R"({"mesh": "Assets/None.gltf"})", NotFound, "None.gltf");
	reject(R"({"meshName": "Sail"})", InvalidArguments, "Flag");
	reject(R"({"path": "Assets/Flag.bin"})", InvalidArguments, ".gvcache");
	reject(R"({"frames": 1})", InvalidArguments, "frames");
	reject(R"({"wind": [1, 2]})", InvalidArguments, "wind");
	reject(R"({"gravity": [1, 2, 3, 4]})", InvalidArguments, "gravity");
	reject(R"({"pinBoxes": [{"min": [0, 0, 0]}]})", InvalidArguments, "max");
	reject(R"({"pinColor": {"colour": [1, 0, 0]}})", InvalidArguments, "colour");
	reject(R"({"colliders": [{"shape": "cone"}]})", InvalidArguments, "shape");
	reject(R"({"colliders": [{"shape": "sphere", "size": 1}]})", InvalidArguments, "size");
	reject(R"({"colliders": [{"shape": "sphere", "radius": "big"}]})", InvalidArguments, "radius");
	reject(R"({"colliders": [{"shape": "box", "rotation": [0, 0, 0, 0]}]})", InvalidArguments, "rotation");
	reject(R"({"colliders": [{"shape": "box", "keys": [{"when": 1}]}]})", InvalidArguments, "when");
	reject(R"({"colliders": [{"shape": "box", "keys": [{"time": 1}, {"time": 0}]}]})", InvalidArguments, "ascending");

	fixture.Context.SetDryRun(true);
	reject("{}", Unsupported, "dry run");
	fixture.Context.SetDryRun(false);

	std::vector<std::string> activities;
	fixture.Context.SetProgressHandler([&activities](float fraction, std::string_view activity) {
		activities.emplace_back(activity);
		return fraction < 0.5f;
	});
	reject("{}", Failed, "cancelled");
	CHECK_FALSE(activities.empty());
	CHECK_FALSE(FileSystem::Exists(fixture.File("Assets/Flag.gvcache")));
}
