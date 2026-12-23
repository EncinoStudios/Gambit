#include <doctest/doctest.h>

#include "Scripting/LuaTestFixture.h"

#include "Gambit/ECS/Components/CoreComponents.h"
#include "Gambit/ECS/System.h"
#include "Gambit/Math/Random.h"
#include "Gambit/Scripting/ScriptValue.h"

#include <array>
#include <chrono>
#include <format>
#include <functional>
#include <string>
#include <utility>
#include <vector>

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

namespace
{
	// Notes the state hash of its world at the end of every tick.
	class HashProbe final : public ISystem
	{
	public:
		explicit HashProbe(std::vector<uint64_t>& hashes)
			: m_Hashes(hashes)
		{}

		[[nodiscard]] std::string_view GetName() const override { return "ZHashProbe"; }
		[[nodiscard]] SystemPhase GetPhase() const override { return SystemPhase::PreRender; }

		void OnUpdate(World& world, TimeStep) override { m_Hashes.push_back(world.ComputeStateHash()); }

	private:
		std::vector<uint64_t>& m_Hashes;
	};
}

TEST_CASE("Scripting: a test simulates its scene exactly as sim.run does, whatever runs before it")
{
	LuaTestFixture fixture;
	fixture.Write("Scripts/Game.lua", R"lua(
Component("Walker", { Steps = Int(0) })
System("Walks", {
	OnCreate = function(world) world:Spawn("Created", { Walker = {}, Transform = {} }) end,
	OnUpdate = function(world, dt)
		for entity, walker, transform in world:Query("Walker", "Transform") do
			walker.Steps = walker.Steps + (Input.IsKeyDown(Key.Space) and 100 or 1)
			transform.Translation.x = transform.Translation.x + world.Random:Float() * dt
		end
		if world.Tick % 5 == 0 then world:Spawn("Late", { Walker = {}, Transform = {} }) end
	end,
})
)lua");
	fixture.Reopen();
	LoadReport load;
	REQUIRE(fixture.Context.LoadScene("Scenes/Main.gscene", load).HasValue());
	REQUIRE(fixture.Context.SetActiveScene("Scenes/Main.gscene").HasValue());
	fixture.Create("Stored", J(R"({"components": {"Walker": {"Steps": 5}}})"));
	fixture.Succeed("scene.save");
	fixture.Write("Tests/Test.lua", R"lua(
Test("A leaves everything behind", { Scene = "Scenes/Main.gscene", Seed = 3, Run = function(t)
	t:PressKey(Key.Space)
	t.World:Spawn("Extra", { Walker = {} })
	t.World.Random:Int(1, 10)
	t:Tick(4)
end })
Test("B plain", { Scene = "Scenes/Main.gscene", Seed = 9, Run = function(t) t:Tick(20) end })
)lua");

	std::vector<std::vector<uint64_t>> hashes;
	hashes.reserve(8); // the probes keep references
	fixture.Context.SetSimulationSetup(
		[&](World& world) { return world.GetScheduler().AddSystem(CreateScope<HashProbe>(hashes.emplace_back())); });
	fixture.Succeed("sim.run", J(R"({"ticks": 20, "seed": 9})"));
	LuaTestRunnerSpecification specification = MakeLuaTestSpecification(fixture.Context);
	const LuaTestReport all = LuaTestRunner(std::move(specification)).Run();
	REQUIRE_MESSAGE(all.Succeeded(), FormatSummary(all));
	REQUIRE(hashes.size() == 3);
	CHECK(hashes[0].size() == 20);
	CHECK(hashes[1].size() == 4);
	CHECK(hashes[2] == hashes[0]);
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

namespace
{
	// A scene or prefab with one entity whose component "Gone" and field "Nope" no registered type can read.
	std::string HalfReadable(std::string_view name)
	{
		return std::format(
			R"({{ "Version": 1, "Name": "{0}", "Entities": [ {{ "UUID": "0x00000000000000AA", "Components": {{
	"Tag": {{ "Name": "{0}" }}, "Transform": {{ "Nope": 3 }}, "Gone": {{ "A": 1 }} }} }} ] }})",
			name);
	}
}

TEST_CASE("Scripting: a test fails when what it loads lacks data that nothing can read")
{
	LuaTestFixture fixture;
	fixture.Write("Scenes/Half.gscene", HalfReadable("Half"));
	fixture.Write("Assets/Half.gprefab", HalfReadable("Half"));
	const LuaTestReport report = fixture.RunSource(R"lua(
Test("starts in it", { Scene = "Scenes/Half.gscene", Run = function(t) t:Expect(t.World:Find("Half")) end })
Test("loads it", { Run = function(t)
	t.World:LoadScene("Scenes/Half.gscene")
	t:Tick()
	t:Expect(t.World:Find("Half"))
end })
Test("instantiates it", { Run = function(t)
	for index = 1, 3 do t.World:Instantiate("Assets/Half.gprefab") end
end })
Test("instantiates it again", { Run = function(t) t.World:Instantiate("Assets/Half.gprefab") end })
Test("does not touch it", { Scene = "Scenes/Main.gscene", Run = function(t) t:Tick() end })
)lua");
	for (const char* name : { "starts in it", "loads it", "instantiates it", "instantiates it again" })
	{
		const LuaTestResult& test = FindTest(report, name);
		CAPTURE(name);
		CHECK(test.Status == LuaTestStatus::Failed);
		REQUIRE(test.Messages.size() == 2);
		CHECK(test.Messages[0].File == "Tests/Test.lua");
		CHECK(test.Messages[0].Line == test.Line);
		const std::string messages = test.Messages[0].Message + "\n" + test.Messages[1].Message;
		CHECK(Contains(messages, "could not be read: "));
		CHECK_MESSAGE(Contains(messages, "/Entities/0/Components/Gone: unknown component"), messages);
		CHECK(Contains(messages, "/Entities/0/Components/Transform/Nope: unknown field"));
	}
	CHECK(FindTest(report, "does not touch it").Status == LuaTestStatus::Passed);
}

TEST_CASE("Scripting: a test fails when physics cannot simulate the content it uses")
{
	const ScopedLogCapture capture;
	LuaTestFixture fixture;
	const LuaTestReport report = fixture.RunSource(R"lua(
Test("flat", { Run = function(t)
	t.World:Spawn("Flat", { Transform = {}, BoxCollider = { HalfExtents = Vec3(1, 0, 1) } })
	t:Tick()
	t:Expect(true)
end })
Test("fine", { Run = function(t)
	local ball = t.World:Spawn("Ball", { Transform = {}, SphereCollider = {}, RigidBody = {} })
	t:Tick()
	t:Expect(ball:Get("Transform").Translation.y < 0)
end })
)lua");
	const LuaTestResult& flat = FindTest(report, "flat");
	CHECK(flat.Status == LuaTestStatus::Failed);
	REQUIRE(flat.Messages.size() == 1);
	CHECK(flat.Messages[0].Line == flat.Line);
	CHECK(Contains(flat.Messages[0].Message, "content that could not be simulated: Physics: 'Flat'"));
	CHECK(FindTest(report, "fine").Status == LuaTestStatus::Passed);
}

TEST_CASE("Scripting: scenes and prefabs that use a component of the tests are read with it in every run")
{
	LuaTestFixture fixture;
	const std::string text = R"({ "Version": 1, "Name": "P", "Entities": [ { "UUID": "0x00000000000000AA",
	"Components": { "Tag": { "Name": "P" }, "OnlyForTests": { "Value": 7 } } } ] })";
	fixture.Write("Assets/P.gprefab", text);
	fixture.Write("Tests/Test.lua", R"lua(
Component("OnlyForTests", { Value = 1 })
Test("uses it", { Run = function(t)
	t:ExpectEq(t.World:Instantiate("Assets/P.gprefab"):Get("OnlyForTests").Value, 7)
end })
)lua");
	fixture.Reopen();
	AssetManager& assets = fixture.Context.GetProject()->GetAssets();
	const AssetHandle handle = assets.GetHandle("Assets/P.gprefab");
	const Result<Ref<Asset>> without = assets.LoadAsset(handle); // cached without the component
	REQUIRE(without.HasValue());
	CHECK((*without)->GetLoadWarnings().size() == 1);

	const LuaTestRunner runner(MakeLuaTestSpecification(fixture.Context));
	const LuaTestReport first = runner.Run();
	CHECK_MESSAGE(first.Succeeded(), FormatSummary(first));
	const Result<Ref<Asset>> after = assets.LoadAsset(handle); // the component is gone again
	REQUIRE(after.HasValue());
	CHECK((*after)->GetLoadWarnings().size() == 1);
	const LuaTestReport second = runner.Run();
	CHECK_MESSAGE(second.Succeeded(), FormatSummary(second));
}

TEST_CASE("Scripting: a tick where none can run fails the test, whoever catches the error")
{
	LuaTestFixture fixture;
	const LuaTestReport report = fixture.RunSource(R"lua(
local kept = {}
System("Probe", {
	OnUpdate = function(world, dt) if kept.update then kept.update() end end,
	OnDestroy = function(world) if kept.destroy then kept.destroy() end end,
})
Test("from a coroutine", { Run = function(t)
	coroutine.wrap(function() pcall(t.Tick, t, 1) end)()
end })
Test("from a resumed coroutine", { Run = function(t)
	coroutine.resume(coroutine.create(function() t:Tick(1) end))
	t:ExpectEq(t.World.Tick, 0)
end })
Test("from a system", { Run = function(t)
	kept.update = function() pcall(t.Tick, t) end
	t:Tick(3)
end })
Test("after the end", { Run = function(t)
	kept.destroy = function() pcall(t.WaitUntil, t, function() return false end) end
	t:Expect(true)
end })
)lua");
	for (const auto& [name, text] :
	     { std::pair("from a coroutine", "from a coroutine"), std::pair("from a resumed coroutine", "from a coroutine"),
	       std::pair("from a system", "while it is ticking"), std::pair("after the end", "once Run has returned") })
	{
		const LuaTestResult& test = FindTest(report, name);
		CAPTURE(name);
		CHECK(test.Status == LuaTestStatus::Error);
		REQUIRE_MESSAGE(test.Messages.size() == 1, FormatSummary(report)); // not also what the watchdog said
		CHECK_MESSAGE(Contains(test.Messages.front().Message, text), FormatSummary(report));
	}
}

TEST_CASE("Scripting: expectations in callbacks, systems and OnDestroy count, and the skip of a system is a skip")
{
	LuaTestFixture fixture;
	const LuaTestReport report = fixture.RunSource(R"lua(
local kept = {}
System("Probe", {
	OnUpdate = function(world, dt) if kept.update then kept.update(world) end end,
	OnDestroy = function(world) if kept.destroy then kept.destroy(world) end end,
})
Test("in a system", { Run = function(t)
	kept.update = function(world) t:ExpectEq(world.Tick, 1) end
	t:Tick(2)
end })
Test("when destroyed", { Run = function(t)
	kept.destroy = function(world) pcall(t.Expect, t, world:Count("Transform") > 0, "nothing left") end
end })
Test("in a coroutine", { Run = function(t)
	coroutine.resume(coroutine.create(function() t:Expect(false) end))
end })
Test("skipped by a system", { Run = function(t)
	kept.update = function() t:Skip("no floor") end
	t:Tick(5)
end })
Test("fails when created", { Run = function(t) t:Expect(true) end })
)lua");
	const LuaTestResult& system = FindTest(report, "in a system");
	REQUIRE(system.Messages.size() == 1);
	CHECK(system.Messages[0].Message == "t:ExpectEq: expected 1, got 2");
	CHECK(system.Messages[0].Tick == 2);
	CHECK(system.Expectations == 2);
	CHECK(FindTest(report, "when destroyed").Status == LuaTestStatus::Failed);
	CHECK(FindTest(report, "in a coroutine").Status == LuaTestStatus::Failed);
	const LuaTestResult& skipped = FindTest(report, "skipped by a system");
	CHECK_MESSAGE(skipped.Status == LuaTestStatus::Skipped, FormatSummary(report));
	CHECK(skipped.SkipReason == "no floor");
	CHECK(skipped.Ticks == 1);

	fixture.Write("Scripts/Broken.lua", R"lua(
System("Broken", { OnCreate = function(world) error("no start") end, OnUpdate = function(world, dt) end })
)lua");
	const LuaTestReport broken = fixture.RunTests(Options("fails when created"));
	const LuaTestResult& created = FindTest(broken, "fails when created");
	CHECK(created.Status == LuaTestStatus::Error);
	CHECK(Contains(created.Messages.at(0).Message, "Broken.OnCreate: no start"));
}

TEST_CASE("Scripting: expectations that compare nothing or the wrong words do not hold")
{
	LuaTestFixture fixture;
	const LuaTestReport report = fixture.RunSource(R"lua(
local function nothing() end
Test("no value", { Run = function(t) t:ExpectEq(nothing()) end })
Test("one value", { Run = function(t) t:ExpectEq(5) end })
Test("explicit nil", { Run = function(t) t:ExpectEq(nil, nil) t:ExpectEq(({}).x, nil) end })
Test("the place of an error is not its message", { Run = function(t)
	t:ExpectError(function() error("apples") end, "Test")
	t:ExpectError(function() error("apples") end, "^apples$")
	t:ExpectError(function() Data.Get(1, 2, 3) end, "Test%.lua")
	t:ExpectError(function() error("see Tests/Test.lua:5: there") end, "^see Tests/Test%.lua:5: there$")
	t:ExpectError(load("error('compiled')"), "^compiled$")
end })
Test("infinity", { Run = function(t)
	t:ExpectNear(math.huge, math.huge)
	t:ExpectNear(Vec2(1, 1) / 0, Vec2(1, 1) / 0)
	t:ExpectNear(math.huge, -math.huge, math.huge)
	t:ExpectNear(math.huge, 1, math.huge)
	t:ExpectNear(0 / 0, 0 / 0, math.huge)
	t:ExpectEq(Vec2(0, 1) / 0, 1)
end })
Test("negative tolerance", { Run = function(t) t:ExpectNear(1, 1, -1) end })
Test("NaN tolerance", { Run = function(t) t:ExpectNear(1, 1, 0 / 0) end })
Test("checks nothing", { Run = function(t) t:Tick() end })
)lua");
	for (const char* name : { "no value", "one value" })
	{
		const LuaTestResult& test = FindTest(report, name);
		CHECK(test.Status == LuaTestStatus::Error);
		CHECK(Contains(test.Messages.at(0).Message, "expected two values"));
	}
	CHECK(FindTest(report, "explicit nil").Status == LuaTestStatus::Passed);
	const LuaTestResult& place = FindTest(report, "the place of an error is not its message");
	REQUIRE_MESSAGE(place.Messages.size() == 2, FormatSummary(report));
	CHECK(Contains(place.Messages[0].Message, "matching \"Test\", got \"apples\""));
	CHECK(place.Messages[1].Line == 9);
	const LuaTestResult& infinity = FindTest(report, "infinity");
	REQUIRE_MESSAGE(infinity.Messages.size() == 4, FormatSummary(report));
	CHECK(infinity.Messages[0].Line == 16);
	CHECK(Contains(infinity.Messages[3].Message, "got Vec2(nan, inf)")); // the same on every platform
	CHECK(FindTest(report, "negative tolerance").Status == LuaTestStatus::Error);
	CHECK(FindTest(report, "NaN tolerance").Status == LuaTestStatus::Error);

	const LuaTestResult& unchecked = FindTest(report, "checks nothing");
	CHECK(unchecked.Status == LuaTestStatus::Passed);
	CHECK(unchecked.Expectations == 0);
	CHECK(report.Summarize().Unchecked == 1);
	CHECK(Contains(FormatSummary(report), "(1 without an expectation)"));
}

TEST_CASE("Scripting: a test sees the systems of the project and of its own file only")
{
	LuaTestFixture fixture;
	fixture.Write("Scripts/Game.lua", R"lua(
Component("Mark", { Game = Int(0), Own = Int(0), Other = Int(0) })
System("Game", { OnUpdate = function(world, dt)
	for entity, mark in world:Query("Mark") do mark.Game = mark.Game + 1 end
end })
Test("in a script", { Run = function(t)
	local e = t.World:Spawn("x", { Mark = {} })
	t:Tick()
	t:ExpectEq(e:Get("Mark").Game, 1)
	t:ExpectEq(e:Get("Mark").Own, 0)
	t:ExpectEq(e:Get("Mark").Other, 0)
end })
)lua");
	// Deeper than the 60 characters that Lua shows of a path by default.
	const std::string directory = "Tests/A directory with a long name/And another one that is just as long";
	fixture.Write(directory + "/Own.lua", R"lua(
System("Own", { OnUpdate = function(world, dt)
	for entity, mark in world:Query("Mark") do mark.Own = mark.Own + 1 end
end })
Test("beside its system", { Run = function(t)
	local e = t.World:Spawn("x", { Mark = {} })
	t:Tick()
	t:ExpectEq(e:Get("Mark").Game, 1)
	t:ExpectEq(e:Get("Mark").Own, 1)
	t:ExpectEq(e:Get("Mark").Other, 0)
	t:Expect(false, "where")
end })
)lua");
	fixture.Write(directory + "/Other.lua", R"lua(
System("Other", { OnUpdate = function(world, dt)
	for entity, mark in world:Query("Mark") do mark.Other = mark.Other + 1 end
end })
)lua");
	const LuaTestReport report = fixture.RunTests();
	CHECK_MESSAGE(FindTest(report, "in a script").Status == LuaTestStatus::Passed, FormatSummary(report));
	const LuaTestResult& own = FindTest(report, "beside its system");
	CHECK(own.File == directory + "/Own.lua");
	REQUIRE_MESSAGE(own.Messages.size() == 1, FormatSummary(report));
	CHECK(own.Messages[0].File == directory + "/Own.lua");
	CHECK(own.Messages[0].Line == 11);
}

TEST_CASE("Scripting: what the functions of t do in C++ counts as work")
{
	LuaTestFixture fixture;
	fixture.Write("Tests/Test.lua", R"lua(
Test("describes a big table", { Run = function(t)
	local big = {}
	for index = 1, 20000 do big[index] = index end
	while true do t:ExpectEq(1, big) end
end })
Test("describes long texts", { Run = function(t)
	local long = setmetatable({}, { __tostring = function() return string.rep("x", 1000000) end })
	while true do t:Log(long) end
end })
Test("presses keys", { Run = function(t) while true do t:Press("Jump") end end })
)lua");
	ScriptLimits limits;
	limits.InstructionsPerCall = 5'000'000;
	const LuaTestReport report = fixture.RunTests({}, limits);
	for (const char* name : { "describes a big table", "describes long texts", "presses keys" })
	{
		const LuaTestResult& test = FindTest(report, name);
		CAPTURE(name);
		CHECK(test.Status == LuaTestStatus::Error);
		CHECK(Contains(test.Messages.back().Message, "instruction limit"));
	}
	// 25 tables, not the 100'000 that the instructions of the loop alone would allow.
	const LuaTestResult& tables = FindTest(report, "describes a big table");
	CHECK(tables.Messages.size() + tables.DroppedMessages < 30);
	CHECK(FindTest(report, "describes long texts").Log.at(0).size() < 2100);
}

namespace
{
	// Does something at tick 5 of every second run only, which a deterministic simulation never would.
	class SecondRunSystem final : public ISystem
	{
	public:
		SecondRunSystem(bool active, std::function<void(World&)> fault)
			: m_Active(active), m_Fault(std::move(fault))
		{}

		[[nodiscard]] std::string_view GetName() const override { return "SecondRun"; }
		[[nodiscard]] SystemPhase GetPhase() const override { return SystemPhase::Update; }

		void OnUpdate(World& world, TimeStep) override
		{
			if (m_Active && world.GetTick() == 5)
			{
				m_Fault(world);
			}
		}

	private:
		bool m_Active;
		std::function<void(World&)> m_Fault;
	};
}

TEST_CASE("Scripting: the replay check names the first tick at which a hidden difference reaches the state")
{
	LuaTestFixture fixture;
	fixture.Write("Scripts/Hidden.lua", R"lua(
local hidden = 0
Component("Shown", { Value = Int(0) })
function Poke() hidden = hidden + 1 end
function ReadHidden() return hidden end
System("Shows", { OnUpdate = function(world, dt)
	if world.Tick ~= 8 then return end
	for entity, shown in world:Query("Shown") do shown.Value = hidden end
end })
)lua");
	fixture.Write("Tests/Test.lua", R"lua(
Test("state", { Run = function(t)
	t.World:Spawn("x", { Shown = {} })
	t:Tick(12)
end })
Test("words", { Run = function(t)
	t:Tick(12)
	t:Log("hidden", ReadHidden())
end })
)lua");
	struct Case
	{
		const char* Name;
		std::function<void(World&)> Fault;
		uint64_t Tick;     // of the test "state"
		bool ReachesWords; // whether "words" ends in another state; otherwise only its log can differ
	};
	const std::array cases = {
		Case{ "an event", [](World& world) { world.Events<ScriptEvent>().Emit(ScriptEvent{ "Extra", {} }); }, 5, true },
		Case{ "a random draw", [](World& world) { static_cast<void>(world.GetRandom().NextU32()); }, 5, true },
		Case{ "an entity with another ID", [](World& world) { world.DestroyEntity(world.CreateEntity("temporary")); },
		      5, true },
		Case{ "a script local", [](World& world) { CHECK(ScriptEngine::Find(world)->Evaluate("Poke()").HasValue()); },
		      8, false },
	};
	for (const Case& fault : cases)
	{
		CAPTURE(fault.Name);
		int runs = 0;
		fixture.Context.SetSimulationSetup([&](World& world) {
			return world.GetScheduler().AddSystem(CreateScope<SecondRunSystem>(runs++ % 2 == 1, fault.Fault));
		});
		LuaTestOptions verify;
		verify.VerifyDeterminism = true;
		const LuaTestReport report = fixture.RunTests(verify);
		const LuaTestResult& state = FindTest(report, "state");
		CHECK(state.Status == LuaTestStatus::Failed);
		REQUIRE_FALSE(state.Messages.empty());
		CHECK_MESSAGE(
			Contains(state.Messages[0].Message, std::format("first differs at tick {} ", fault.Tick)),
			state.Messages[0].Message);
		CHECK(state.Messages[0].Tick == fault.Tick);
		const LuaTestResult& words = FindTest(report, "words");
		CHECK(words.Status == LuaTestStatus::Failed);
		REQUIRE_FALSE(words.Messages.empty());
		if (!fault.ReachesWords)
		{
			CHECK(
				Contains(words.Messages[0].Message, "went differently (first: log: hidden 0; second: log: hidden 1)"));
		}
	}
}
