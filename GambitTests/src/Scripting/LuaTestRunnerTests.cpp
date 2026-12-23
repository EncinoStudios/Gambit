#include <doctest/doctest.h>

#include "Scripting/LuaTestFixture.h"

#include "Gambit/ECS/Components/CoreComponents.h"
#include "Gambit/ECS/System.h"

#include <chrono>
#include <string>

// The Lua test runner (D-041, D-095): discovery and filtering, what a failing test reports, and that no test can hang,
// crash or reach into another.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	bool Contains(std::string_view text, std::string_view part)
	{
		return text.find(part) != std::string_view::npos;
	}

	LuaTestOptions Options(std::string_view filter, std::string_view tag = {})
	{
		LuaTestOptions options;
		options.Filter = filter;
		options.Tag = tag;
		return options;
	}
}

TEST_CASE("Scripting: the test runner finds the tests of Scripts and Tests and filters them by name and tag")
{
	LuaTestFixture fixture;
	fixture.Write("Scripts/Feature.lua", R"lua(
Test("Spin in the script", { Tags = { "gameplay" }, Run = function(t) end })
)lua");
	fixture.Write("Tests/Nested/Other.lua", R"lua(
Test("Spin elsewhere", { Run = function(t) end })
Test("Door opens", { Tags = { "gameplay", "doors" }, Timeout = 10, Seed = 7, Run = function(t) end })
)lua");
	fixture.Reopen();
	const LuaTestRunner runner(MakeLuaTestSpecification(fixture.Context));

	const Result<LuaTestList> all = runner.Discover();
	REQUIRE(all.HasValue());
	CHECK(all->LoadErrors.empty());
	REQUIRE(all->Tests.size() == 3);
	CHECK(all->Tests[0].Name == "Spin in the script");
	CHECK(all->Tests[1].Location.File == "Tests/Nested/Other.lua");
	CHECK(all->Tests[2].Seed == 7u);

	CHECK(runner.Discover(Options("Spin"))->Tests.size() == 2);
	CHECK(runner.Discover(Options("", "doors"))->Tests.size() == 1);
	CHECK(runner.Discover(Options("Spin", "gameplay"))->Tests.size() == 1);

	const LuaTestReport filtered = runner.Run(Options("Door"));
	REQUIRE(filtered.Tests.size() == 1);
	CHECK(filtered.Succeeded());
	CHECK(filtered.Tests.front().Seed == 7);
}

TEST_CASE("Scripting: no matching test and a script that does not load fail the run")
{
	LuaTestFixture fixture;
	const LuaTestReport none = fixture.RunTests();
	CHECK_FALSE(none.Succeeded());
	CHECK(Contains(none.Problem, "no test"));

	const LuaTestReport unmatched = fixture.RunSource(R"lua(Test("a", { Run = function(t) end }))lua", Options("zzz"));
	CHECK_FALSE(unmatched.Succeeded());
	CHECK(Contains(unmatched.Problem, "zzz"));
	CHECK(unmatched.Tests.empty());

	fixture.Write("Tests/Broken.lua", "Test(\"b\", { Run = function(t) end })\nlocal x = = 1\n");
	const LuaTestReport broken = fixture.RunTests();
	CHECK_FALSE(broken.Succeeded());
	CHECK(broken.Tests.empty());
	REQUIRE(broken.LoadErrors.size() == 1);
	CHECK(broken.LoadErrors.front().File == "Tests/Broken.lua");
	CHECK(broken.LoadErrors.front().Line == 2);
	CHECK(Contains(FormatSummary(broken), "Tests/Broken.lua:2:"));
}

TEST_CASE("Scripting: a failed expectation reports the test, its line, both values and the tick, and the test goes on")
{
	LuaTestFixture fixture;
	const LuaTestReport report = fixture.RunSource(R"lua(Test("values", { Run = function(t)
	t:Tick(3)
	t:ExpectEq(1 + 1, 3, "arithmetic")
	t:ExpectEq({ 1, 2, name = "a" }, { 1, 2, name = "a" })
	t:ExpectEq({ 1, 2 }, { 1, 2, 3 })
	t:ExpectNear(Vec3(1, 2, 3), Vec3(1, 2, 3.5), 0.1)
	t:ExpectNear(1.0, 1.0 + 1e-7)
	t:ExpectTrue(1)
	t:ExpectFalse(false)
	t:Expect(nil, "nothing")
	t:ExpectError(function() end)
	t:ExpectError(function() error("apples") end, "pears")
	t:ExpectError(function() error("apples") end, "appl.s")
	t:ExpectError(function() Data.Get("Data/None.csv", "x") end, "None")
	t:Log("reached", Vec3(1, 0, 0), 42)
end })
)lua");
	const LuaTestResult& test = FindTest(report, "values");
	CHECK(test.Status == LuaTestStatus::Failed);
	CHECK(test.Ticks == 3);
	REQUIRE(test.Messages.size() == 7);
	CHECK(test.Messages[0].File == "Tests/Test.lua");
	CHECK(test.Messages[0].Line == 3);
	CHECK(test.Messages[0].Tick == 3);
	CHECK(test.Messages[0].Message == "t:ExpectEq: expected 3, got 2: arithmetic");
	CHECK(test.Messages[1].Message == "t:ExpectEq: expected {1, 2, 3}, got {1, 2}");
	CHECK(Contains(test.Messages[2].Message, "Vec3(1, 2, 3.5)"));
	CHECK(test.Messages[3].Message == "t:ExpectTrue: expected true, got 1");
	CHECK(test.Messages[4].Line == 10);
	CHECK(Contains(test.Messages[5].Message, "raised no error"));
	CHECK(Contains(test.Messages[6].Message, "matching \"pears\""));
	CHECK(test.Log == std::vector<std::string>{ "reached Vec3(1, 0, 0) 42" });
	const std::string summary = FormatSummary(report);
	CHECK(Contains(summary, "FAIL values: Tests/Test.lua:3: t:ExpectEq: expected 3, got 2: arithmetic (tick 3)"));
	CHECK(Contains(summary, "log: reached"));
}

TEST_CASE("Scripting: script errors stop their test with a traceback and leave the others alone")
{
	LuaTestFixture fixture;
	fixture.Write("Scripts/Game.lua", R"lua(
Component("Fragile", { Value = 1 })
System("Breaks", {
	OnUpdate = function(world, dt)
		for entity, fragile in world:Query("Fragile") do
			local nothing = nil
			nothing.x = fragile.Value
		end
	end,
})
)lua");
	const LuaTestReport report = fixture.RunSource(R"lua(local count = 0
Test("raises", { Run = function(t)
	local function inner() error("boom") end
	inner()
end })
Test("system", { Run = function(t)
	t.World:Spawn("x", { Fragile = {} })
	t:Tick(2)
end })
Test("state", { Run = function(t)
	count = count + 1
	t:ExpectEq(count, 1)
	t:ExpectEq(t.World:Count("Fragile"), 0)
	t:ExpectEq(t.World.Tick, 0)
	t:Tick(1)
end })
Test("global", { Run = function(t) Leak = 1 end })
Test("after", { Run = function(t) t:ExpectEq(Leak, nil) end })
)lua");
	const LuaTestResult& raises = FindTest(report, "raises");
	CHECK(raises.Status == LuaTestStatus::Error);
	REQUIRE(raises.Messages.size() == 1);
	CHECK(raises.Messages[0].Line == 3);
	CHECK(Contains(raises.Messages[0].Message, "boom"));
	CHECK(Contains(raises.Messages[0].Traceback, "Tests/Test.lua:4"));

	const LuaTestResult& system = FindTest(report, "system");
	CHECK(system.Status == LuaTestStatus::Error);
	REQUIRE(system.Messages.size() == 1);
	CHECK(system.Messages[0].File == "Scripts/Game.lua");
	CHECK(system.Messages[0].Line == 7);
	CHECK(system.Messages[0].Tick == 1);
	CHECK(Contains(system.Messages[0].Message, "Breaks.OnUpdate"));
	CHECK(system.Ticks == 2);

	CHECK(FindTest(report, "state").Status == LuaTestStatus::Passed);
	CHECK(FindTest(report, "global").Status == LuaTestStatus::Error);
	CHECK(FindTest(report, "after").Status == LuaTestStatus::Passed);
	CHECK(Contains(FormatSummary(report), "ERROR raises: Tests/Test.lua:3:"));
}

TEST_CASE("Scripting: a test is bounded by its Timeout, which pcall cannot swallow")
{
	LuaTestFixture fixture;
	const LuaTestReport report = fixture.RunSource(R"lua(
Test("exact", { Timeout = 5, Run = function(t) t:Tick(5) end })
Test("over", { Timeout = 5, Run = function(t) t:Tick(6) end })
Test("swallows", { Timeout = 5, Run = function(t)
	while true do pcall(t.Tick, t, 10) end
end })
Test("swallows once", { Timeout = 5, Run = function(t)
	pcall(t.Tick, t, 10)
end })
Test("in a coroutine", { Timeout = 5, Run = function(t)
	local resume = coroutine.wrap(function() pcall(t.Tick, t, 1) end)
	resume()
end })
Test("never true", { Timeout = 5, Run = function(t)
	t:WaitUntil(function() return false end, 100)
end })
Test("never true within the limit", { Run = function(t)
	t:ExpectFalse(t:WaitUntil(function() return false end, 3))
	t:ExpectEq(t.World.Tick, 3)
	t:ExpectTrue(t:WaitUntil(function() return t.World.Tick >= 6 end))
	t:ExpectEq(t.World.Tick, 6)
end })
Test("too long", { Timeout = 100000000, Run = function(t) end })
)lua");
	CHECK(FindTest(report, "exact").Status == LuaTestStatus::Passed);
	for (const char* name : { "over", "swallows", "swallows once", "never true" })
	{
		const LuaTestResult& test = FindTest(report, name);
		CHECK(test.Status == LuaTestStatus::Failed);
		REQUIRE_FALSE(test.Messages.empty());
		CHECK_MESSAGE(Contains(test.Messages.back().Message, "timed out"), name, ": ", test.Messages.back().Message);
		CHECK(test.Ticks <= 5);
	}
	const LuaTestResult& coroutine = FindTest(report, "in a coroutine");
	CHECK(coroutine.Status == LuaTestStatus::Passed); // the refusal is an ordinary error
	CHECK(coroutine.Ticks == 0);
	const LuaTestResult& waits = FindTest(report, "never true within the limit");
	REQUIRE(waits.Messages.size() == 1);
	CHECK(Contains(waits.Messages[0].Message, "still false after 3 ticks"));
	CHECK(FindTest(report, "too long").Status == LuaTestStatus::Error);
}

TEST_CASE("Scripting: the watchdog ends tests that run away, also when they catch its error")
{
	LuaTestFixture fixture;
	fixture.Write("Scripts/Game.lua", R"lua(
Component("Loop", {})
System("Loops", {
	OnUpdate = function(world, dt)
		if world:Count("Loop") > 0 then while true do end end
	end,
})
System("Works", {
	OnUpdate = function(world, dt)
		local sum = 0
		for index = 1, 30000 do sum = sum + index end
	end,
})
)lua");
	fixture.Write("Tests/Test.lua", R"lua(
Test("loops", { Run = function(t) while true do end end })
Test("catches", { Run = function(t) pcall(function() while true do end end) end })
Test("catches forever", { Run = function(t) while true do pcall(function() while true do end end) end end })
Test("catches in a coroutine", { Run = function(t)
	coroutine.resume(coroutine.create(function() while true do end end))
end })
Test("expects it", { Run = function(t) t:ExpectError(function() while true do end end) end })
Test("system loops", { Run = function(t)
	t.World:Spawn("x", { Loop = {} })
	t:Tick()
end })
Test("many ticks", { Run = function(t)
	t:Tick(100)
	for index = 1, 100000 do end
end })
Test("too much in all", { Timeout = 1000000, Run = function(t) t:Tick(1000000) end })
Test("skips", { Run = function(t)
	pcall(t.Skip, t, "no gamepad")
	t:Expect(false)
end })
)lua");
	ScriptLimits limits;
	limits.InstructionsPerCall = 1'000'000; // every system call fits; all of them together do not
	const LuaTestReport report = fixture.RunTests({}, limits);
	for (const char* name :
	     { "loops", "catches", "catches forever", "catches in a coroutine", "expects it", "system loops" })
	{
		const LuaTestResult& test = FindTest(report, name);
		CHECK_MESSAGE(test.Status == LuaTestStatus::Error, name);
		REQUIRE_FALSE(test.Messages.empty());
		CHECK_MESSAGE(
			Contains(test.Messages.back().Message, "instruction limit"), name, ": ", test.Messages.back().Message);
	}
	// 100 ticks of 100'000 instructions and the test's own 100'000 are far more than one call may run.
	const LuaTestResult& many = FindTest(report, "many ticks");
	CHECK_MESSAGE(many.Status == LuaTestStatus::Passed, FormatSummary(report));
	CHECK(many.Ticks == 100);
	const LuaTestResult& much = FindTest(report, "too much in all");
	CHECK(much.Status == LuaTestStatus::Failed);
	CHECK(Contains(much.Messages.back().Message, "more work than one test may"));
	CHECK(much.Ticks < 2000);
	const LuaTestResult& skips = FindTest(report, "skips");
	CHECK(skips.Status == LuaTestStatus::Skipped);
	CHECK(skips.SkipReason == "no gamepad");
	CHECK(skips.Messages.empty());
}

TEST_CASE("Scripting: what a hostile test records is bounded")
{
	LuaTestFixture fixture;
	const LuaTestReport report = fixture.RunSource(R"lua(
Test("flood", { Run = function(t)
	for index = 1, 500 do t:Expect(false, string.rep("x", 10000)) end
	for index = 1, 500 do t:Log(string.rep("y", 1000)) end
	local nested = {}
	nested[1], nested[2] = nested, nested
	t:ExpectEq(nested, 1)
end })
Test("memory", { Run = function(t)
	local all = {}
	while true do all[#all + 1] = string.rep("z", 1000000) .. #all end
end })
Test("self", { Run = function(t)
	local a, b = {}, {}
	for index = 1, 100 do a[index], b[index] = a, b end
	t:ExpectEq(a, b)
end })
Test("after", { Run = function(t) end })
)lua");
	const LuaTestResult& flood = FindTest(report, "flood");
	CHECK(flood.Messages.size() == MaxLuaTestMessages);
	CHECK(flood.DroppedMessages == 500 - MaxLuaTestMessages + 1);
	CHECK(flood.Messages.front().Message.size() < 5000);
	CHECK(flood.Log.size() < 100);
	CHECK(FindTest(report, "memory").Status == LuaTestStatus::Error);
	CHECK(FindTest(report, "self").Status != LuaTestStatus::Passed);
	CHECK(FindTest(report, "after").Status == LuaTestStatus::Passed);
}

TEST_CASE("Scripting: a test may load a scene, runs from the project's seed and keeps t to itself")
{
	LuaTestFixture fixture;
	fixture.Write("Scripts/Game.lua", R"lua(
local kept = {}
Component("Marker", { Value = 3 })
System("Keeps", { OnUpdate = function(world, dt) if kept.t then kept.t:Tick() end end })
Test("uses t from a system", { Run = function(t)
	kept.t = t
	t:Tick()
end })
)lua");
	fixture.Reopen();
	LoadReport load;
	REQUIRE(fixture.Context.LoadScene("Scenes/Main.gscene", load).HasValue());
	REQUIRE(fixture.Context.SetActiveScene("Scenes/Main.gscene").HasValue());
	fixture.Create("Stored", J(R"({"components": {"Marker": {"Value": 5}}})"));
	fixture.Succeed("scene.save");

	const LuaTestReport report = fixture.RunSource(R"lua(
local first
Test("scene", { Scene = "Scenes/Main.gscene", Run = function(t)
	local marker = t.World:Find("Stored")
	t:ExpectEq(marker:Get("Marker").Value, 5)
end })
Test("missing scene", { Scene = "Scenes/None.gscene", Run = function(t) end })
Test("seed", { Seed = 1, Run = function(t) t:ExpectEq(t.World.Random:Int(1, 1000000), 0) end })
Test("default seed", { Run = function(t) t:ExpectEq(t.World.Random:Int(1, 1000000), 0) end })
Test("other seed", { Seed = 2, Run = function(t) t:ExpectEq(t.World.Random:Int(1, 1000000), 0) end })
)lua");
	CHECK(FindTest(report, "scene").Status == LuaTestStatus::Passed);
	const LuaTestResult& missing = FindTest(report, "missing scene");
	CHECK(missing.Status == LuaTestStatus::Error);
	CHECK(Contains(missing.Messages.at(0).Message, "Scenes/None.gscene"));
	const std::string seeded = FindTest(report, "seed").Messages.at(0).Message;
	CHECK(FindTest(report, "default seed").Messages.at(0).Message == seeded); // the project's seed is 1
	CHECK(FindTest(report, "other seed").Messages.at(0).Message != seeded);

	const LuaTestResult& keeps = FindTest(report, "uses t from a system");
	CHECK(keeps.Status == LuaTestStatus::Error);
	CHECK(Contains(keeps.Messages.at(0).Message, "while it is ticking"));
}

TEST_CASE("Scripting: components that only tests declare leave the registry with the run")
{
	LuaTestFixture fixture;
	const LuaTestReport report = fixture.RunSource(R"lua(
Component("OnlyForTests", { Value = 1 })
Test("uses it", { Run = function(t)
	t.World:Spawn("x", { OnlyForTests = {} })
	t:ExpectEq(t.World:Count("OnlyForTests"), 1)
end })
)lua");
	CHECK(report.Succeeded());
	CHECK(fixture.Types.FindComponent("OnlyForTests") == nullptr);
}

namespace
{
	// Writes what the wall clock says into every Transform: what a simulation must never do (D-011).
	class WallClockSystem final : public ISystem
	{
	public:
		[[nodiscard]] std::string_view GetName() const override { return "WallClock"; }
		[[nodiscard]] SystemPhase GetPhase() const override { return SystemPhase::Update; }

		void OnUpdate(World& world, TimeStep) override
		{
			const auto now = std::chrono::steady_clock::now().time_since_epoch();
			const auto noise =
				static_cast<float>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count() % 1'000'003);
			for (auto [entity, transform] : world.GetRegistry().view<TransformComponent>().each())
			{
				transform.Translation.x = noise;
			}
		}
	};

	constexpr const char* ReplayTests = R"lua(
Test("spawns", { Run = function(t)
	t.World:Spawn("x", { Transform = {} })
	t:Tick(30)
end })
Test("asks for a replay", { Run = function(t)
	t:RecordReplay()
	t.World:Spawn("x", { Transform = {} })
	t:Tick(30)
end })
Test("random", { Run = function(t)
	for index = 1, 20 do
		t.World:Spawn("r", { Transform = { Translation = Vec3(t.World.Random:Float(), math.random(), 0) } })
		t:Tick()
	end
end })
)lua";
}

TEST_CASE("Scripting: running every test twice finds non-determinism and its first tick")
{
	LuaTestFixture fixture;
	LuaTestOptions verify;
	verify.VerifyDeterminism = true;
	const LuaTestReport clean = fixture.RunSource(ReplayTests, verify);
	CHECK_MESSAGE(clean.Succeeded(), FormatSummary(clean));

	fixture.Context.SetSimulationSetup(
		[](World& world) { return world.GetScheduler().AddSystem(CreateScope<WallClockSystem>()); });
	const LuaTestReport unchecked = fixture.RunTests();
	CHECK(FindTest(unchecked, "spawns").Status == LuaTestStatus::Passed);
	const LuaTestResult& asked = FindTest(unchecked, "asks for a replay");
	CHECK(asked.Status == LuaTestStatus::Failed);

	const LuaTestReport checked = fixture.RunTests(verify);
	const LuaTestResult& spawns = FindTest(checked, "spawns");
	CHECK(spawns.Status == LuaTestStatus::Failed);
	REQUIRE(spawns.Messages.size() == 1);
	CHECK(spawns.Messages[0].Tick == 1);
	CHECK(Contains(spawns.Messages[0].Message, "not deterministic: the state hash first differs at tick 1"));
}

TEST_CASE("Scripting: a second run that ends differently is non-determinism too")
{
	LuaTestFixture fixture;
	int runs = 0;
	fixture.Context.SetSimulationSetup([&runs](World& world) -> Result<void> {
		if (++runs == 2)
		{
			world.CreateEntity("only in the second run");
		}
		return {};
	});
	const LuaTestReport report = fixture.RunSource(R"lua(
Test("counts", { Run = function(t)
	t:RecordReplay()
	t:Tick(2)
end })
)lua");
	const LuaTestResult& test = FindTest(report, "counts");
	CHECK(test.Status == LuaTestStatus::Failed);
	CHECK(Contains(test.Messages.at(0).Message, "not deterministic"));
}

TEST_CASE("Scripting: tests drive actions, keys, the mouse and gamepads through the tick's input")
{
	LuaTestFixture fixture;
	fixture.Write("Scripts/Input.lua", R"lua(
Component("Seen", {
	Jumps = Int(0), Releases = Int(0), Move = Vec2(), Look = Vec2(), Keys = Int(0), Scroll = Vec2(), Mouse = Vec2(),
	Stick = 0.0, Pad = false,
})
System("Read", {
	OnUpdate = function(world, dt)
		for entity, seen in world:Query("Seen") do
			if Input.WasPressed("Jump") then seen.Jumps = seen.Jumps + 1 end
			if Input.WasReleased("Jump") then seen.Releases = seen.Releases + 1 end
			if Input.IsKeyDown(Key.F) then seen.Keys = seen.Keys + 1 end
			seen.Move = Input.GetAxis2D("Move")
			seen.Look = Input.GetAxis2D("Look")
			seen.Scroll = Input.Scroll()
			seen.Mouse = Input.MousePosition()
			seen.Stick = Input.GamepadAxis(GamepadAxis.LeftX)
			seen.Pad = Input.IsGamepadButtonDown(GamepadButton.B, 2)
		end
	end,
})
)lua");
	const LuaTestReport report = fixture.RunSource(R"lua(
Test("input", { Run = function(t)
	local e = t.World:Spawn("probe", { Seen = {} })
	local function seen() return e:Get("Seen") end
	t:Press("Jump") t:Tick(2)
	t:ExpectEq(seen().Jumps, 1)
	t:Release("Jump") t:Tick()
	t:ExpectEq(seen().Releases, 1)
	t:PressKey(Key.Space) t:Tick()
	t:ExpectEq(seen().Jumps, 2)
	t:ReleaseKey(Key.Space)
	t:PressKey(Key.F) t:Tick() t:ReleaseKey(Key.F) t:Tick()
	t:ExpectEq(seen().Keys, 1)
	t:SetAxis2D("Move", Vec2(0, 1)) t:Tick()
	t:ExpectNear(seen().Move, Vec2(0, 1))
	t:SetAxis2D("Move", Vec2(0, 0)) t:Tick()
	t:ExpectNear(seen().Move, Vec2(0, 0))
	t:MoveMouse(Vec2(5, -3)) t:Scroll(Vec2(0, 2)) t:Tick()
	t:ExpectNear(seen().Scroll, Vec2(0, 2))
	t:ExpectNear(seen().Mouse, Vec2(5, -3))
	t:Expect(seen().Look.x ~= 0, "mouse delta")
	t:Tick()
	t:ExpectNear(seen().Scroll, Vec2(0, 0))
	t:ExpectNear(seen().Look, Vec2(0, 0))
	t:SetMousePosition(Vec2(100, 50)) t:Tick()
	t:ExpectNear(seen().Mouse, Vec2(100, 50))
	t:ExpectNear(seen().Look, Vec2(0, 0))
	t:SetGamepadAxis(GamepadAxis.LeftX, -1)
	t:PressGamepadButton(GamepadButton.B, 2)
	t:Tick()
	t:ExpectNear(seen().Stick, -1)
	t:ExpectTrue(seen().Pad)
	t:ReleaseGamepadButton(GamepadButton.B, 2) t:Tick()
	t:ExpectFalse(seen().Pad)

	t:ExpectError(function() t:Press("Fly") end, "no input action 'Fly'")
	t:ExpectError(function() t:Press("Move") end, "is an axis")
	t:ExpectError(function() t:SetAxis2D("Jump", Vec2()) end, "Jump")
	t:ExpectError(function() t:SetAxis2D("Move", Vec2(0 / 0, 0)) end, "finite")
	t:ExpectError(function() t:PressKey("Space") end, "Key constant")
	t:ExpectError(function() t:PressGamepadButton(GamepadButton.A, 5) end, "1 to 4")
	t:ExpectError(function() t:Tick(-1) end, "number of ticks")
	t:ExpectError(function() t:ExpectNear(1, Vec2()) end, "one type")
	t:ExpectError(function() t:RecordReplay() end, "before the first tick")
end })
)lua");
	const LuaTestResult& test = FindTest(report, "input");
	CHECK_MESSAGE(test.Status == LuaTestStatus::Passed, FormatSummary(report));
}
