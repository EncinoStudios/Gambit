#include <doctest/doctest.h>

#include "Scripting/LuaTestFixture.h"

#include <string>

// test.list and test.run (D-096).

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr const char* TwoTests = R"lua(
Test("passes", { Tags = { "quick" }, Timeout = 20, Run = function(t) t:Tick(2) end })
Test("fails", { Run = function(t) t:ExpectEq(1, 2) end })
)lua";
}

TEST_CASE("Automation: test.list reports the tests of the project")
{
	LuaTestFixture fixture;
	fixture.Write("Tests/Two.lua", TwoTests);
	fixture.Reopen();

	const Json all = fixture.Succeed("test.list");
	CHECK(all.at("count") == 2);
	CHECK(all.at("tests").at(0).at("name") == "passes");
	CHECK(all.at("tests").at(0).at("file") == "Tests/Two.lua");
	CHECK(all.at("tests").at(0).at("line") == 2);
	CHECK(all.at("tests").at(0).at("timeout") == 20);
	CHECK(all.at("tests").at(1).at("timeout") == DefaultLuaTestTimeout);
	CHECK(fixture.Succeed("test.list", J(R"({"tag": "quick"})")).at("count") == 1);
	CHECK(fixture.Succeed("test.list", J(R"({"filter": "zzz"})")).at("count") == 0);

	fixture.Write("Tests/Broken.lua", "x = (");
	fixture.Reopen();
	const CommandResult broken = fixture.Reject("test.list", Json::object(), CommandErrorCode::Failed);
	CHECK(broken.Message.find("Tests/Broken.lua:1:") != std::string::npos);
}

TEST_CASE("Automation: test.run returns the results also when tests fail")
{
	LuaTestFixture fixture;
	fixture.Write("Tests/Two.lua", TwoTests);
	fixture.Reopen();

	const Json passed = fixture.Succeed("test.run", J(R"({"filter": "passes", "verifyDeterminism": true})"));
	CHECK(passed.at("passed") == 1);
	CHECK(passed.at("tests").at(0).at("ticks") == 2);
	CHECK_FALSE(passed.contains("junit"));

	const CommandResult failed = fixture.Reject("test.run", J(R"({"junit": true})"), CommandErrorCode::Failed);
	CHECK(failed.Message.find("FAIL fails: Tests/Two.lua:3: t:ExpectEq: expected 2, got 1") != std::string::npos);
	CHECK(failed.Data.at("failed") == 1);
	CHECK(failed.Data.at("tests").at(1).at("messages").at(0).at("line") == 3);
	CHECK(failed.Data.at("junit").get<std::string>().starts_with("<?xml"));
	CHECK(failed.ToJson().at("data").at("total") == 2);

	const CommandResult none = fixture.Reject("test.run", J(R"({"filter": "zzz"})"), CommandErrorCode::NotFound);
	CHECK(none.Data.at("total") == 0);
}

TEST_CASE("Automation: test commands need a project")
{
	AutomationFixture fixture;
	fixture.Reject("test.run", Json::object(), CommandErrorCode::NoProject);
	fixture.Reject("test.list", Json::object(), CommandErrorCode::NoProject);
}
