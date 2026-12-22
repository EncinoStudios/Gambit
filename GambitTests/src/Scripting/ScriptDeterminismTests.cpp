#include <doctest/doctest.h>

#include "Scripting/ScriptTestSupport.h"

#include <string_view>
#include <vector>

// A simulation driven by scripts is a function of its seed (D-011): the state hashes of two runs are equal tick by
// tick.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr std::string_view Script = R"lua(
Component("Ball", { Velocity = Vec3(), Age = 0.0, Bounces = Int(0), Tags = Array(String), State = "" })
Component("Counter", { Spawned = Int(0), Destroyed = Int(0), Heard = Int(0) })

local Mood = StateMachine.New({
	Field = "State",
	Initial = "Calm",
	States = {
		Calm = { Update = function(e, ball) if ball.Bounces > 1 then return "Angry" end end },
		Angry = { Enter = function(e, ball) ball.Velocity = ball.Velocity * 1.1 end },
	},
})

System("Spawner", {
	OnCreate = function(world) world:Spawn("Counter", { Counter = {} }) end,
	OnUpdate = function(world, dt)
		local _, counter = world:QueryFirst("Counter")
		if world.Tick % 5 == 0 then
			local direction = world.Random:InsideUnitSphere()
			world:Spawn("Ball", {
				Transform = { Translation = Vec3(math.random() * 4 - 2, 3, 0) },
				Ball = { Velocity = direction * world.Random:Range(1, 5), Tags = { "t" .. math.random(1, 9) } },
			})
			counter.Spawned = counter.Spawned + 1
		end
		for _, hit in ipairs(world:Events("Bounce")) do
			counter.Heard = counter.Heard + hit.Count
		end
	end,
})

System("Motion", {
	Order = 1,
	OnUpdate = function(world, dt)
		local bounces = {}
		for e, ball, transform in world:Query("Ball", "Transform") do
			ball.Age = ball.Age + dt
			ball.Velocity = ball.Velocity + Vec3(0, -9.81, 0) * dt
			local position = transform.Translation + ball.Velocity * dt
			if position.y < 0 then
				position.y = -position.y
				ball.Velocity.y = -ball.Velocity.y * 0.8
				ball.Bounces = ball.Bounces + 1
				bounces[ball.Tags[1]] = (bounces[ball.Tags[1]] or 0) + 1
			end
			transform.Translation = position
			transform.Rotation = Quat.AngleAxis(math.sin(ball.Age) * dt, Vec3(0, 1, 0)) * transform.Rotation
			Mood:Update(e, ball, dt)
			if ball.Age > 2 or world.Random:Bool(0.002) then
				local _, counter = world:QueryFirst("Counter")
				counter.Destroyed = counter.Destroyed + 1
				e:Destroy()
			end
		end
		for tag, count in SortedPairs(bounces) do
			world:Emit("Bounce", { Tag = tag, Count = count })
		end
	end,
})
)lua";

	std::vector<uint64_t> Run(uint64_t seed)
	{
		ScriptFixture fixture;
		fixture.Scene->SetSeed(seed);
		fixture.Start(Script);
		std::vector<uint64_t> hashes;
		for (int tick = 0; tick < 600; ++tick)
		{
			fixture.Tick();
			hashes.push_back(fixture.Scene->ComputeStateHash());
		}
		REQUIRE(fixture.Engine->GetErrors().empty());
		// The run did something of everything.
		const ScriptValue counts = fixture.Eval(
			"local _, c = (...):QueryFirst('Counter') return c.Spawned > 100 and c.Destroyed > 50 and c.Heard > 10");
		REQUIRE(counts == ScriptValue(true));
		return hashes;
	}
}

TEST_CASE("Scripting: 600 ticks of a scripted simulation hash identically across runs" * doctest::test_suite("slow"))
{
	const std::vector<uint64_t> first = Run(1234);
	const std::vector<uint64_t> second = Run(1234);
	REQUIRE(first.size() == 600);
	CHECK(first == second);
	CHECK(Run(1235) != first);
}
