#include <doctest/doctest.h>

#include "Gambit/Animation/AnimationTime.h"

#include <string>
#include <vector>

using namespace Gambit;

namespace
{
	// A clip of one second with events at both ends and in the middle.
	const std::vector<AnimationMarker> Events{ { 0.0, "start" }, { 0.5, "middle" }, { 1.0, "end" } };

	struct Player
	{
		double Time = 0.0;
		bool Loop = true;
		bool Fresh = true;
		ClipAdvance Last;

		// The names of the events one step passes.
		std::string Step(double delta)
		{
			std::vector<const AnimationMarker*> passed;
			Last = AdvanceClipTime(1.0, Events, Time, delta, Loop, Fresh, passed);
			Time = Last.Time;
			Fresh = false;
			std::string names;
			for (const AnimationMarker* event : passed)
			{
				names += (names.empty() ? "" : " ") + event->Name;
			}
			return names;
		}
	};
}

TEST_CASE("Animation: looping time passes every event exactly once per loop, forwards")
{
	Player player;
	CHECK(player.Step(0.25) == "start");
	CHECK(player.Step(0.25) == "middle");
	CHECK(player.Step(0.25) == "");
	CHECK(player.Step(0.25) == "end start"); // the end of a pass before the start of the next
	CHECK(player.Time == 0.0);
	CHECK(player.Last.Passes == 1);
	CHECK(player.Step(0.5) == "middle");
	// A step over several loops.
	CHECK(player.Step(2.25) == "end start middle end start middle");
	CHECK(player.Time == doctest::Approx(0.75));
	CHECK(player.Last.Passes == 2);

	// Sixty steps of a sixtieth do not add up to exactly one second: still once each.
	Player sixty;
	std::string all;
	for (int tick = 0; tick < 600; ++tick)
	{
		const std::string names = sixty.Step(static_cast<double>(1.0f / 60.0f));
		all += names.empty() ? "" : names + "|";
	}
	size_t ends = 0;
	for (size_t at = all.find("end start"); at != std::string::npos; at = all.find("end start", at + 1))
	{
		++ends;
	}
	CHECK(ends == 10);
}

TEST_CASE("Animation: the rounding of a step makes no event fire twice or never")
{
	// Sums of these land a little before or behind the times of the events.
	for (const int perSecond : { 10, 20, 30, 50, 60, 100, 120, 144, 1000 })
	{
		for (const float sign : { 1.0f, -1.0f })
		{
			CAPTURE(perSecond);
			CAPTURE(sign);
			const float step = sign / static_cast<float>(perSecond);
			Player player;
			int middles = 0;
			int others = 0;
			// Five and a quarter seconds: every event lies on a whole step.
			player.Step(0.0);
			for (int tick = 0; tick < perSecond * 21 / 4; ++tick)
			{
				const std::string names = player.Step(static_cast<double>(step));
				middles += names == "middle" ? 1 : 0;
				others += names == "end start" || names == "start end" ? 1 : 0;
				CHECK((names.empty() || names == "middle" || names == "end start" || names == "start end"));
			}
			CHECK(middles == 5);
			CHECK(others == 5);
		}
	}
}

TEST_CASE("Animation: time running backwards passes events in reverse order")
{
	Player player;
	player.Time = 0.75;
	player.Fresh = false;
	CHECK(player.Step(-0.5) == "middle");
	CHECK(player.Step(-0.25) == "start end"); // over the start into the previous pass
	CHECK(player.Time == 0.0);
	CHECK(player.Step(-0.25) == "");
	CHECK(player.Time == doctest::Approx(0.75));
	CHECK(player.Last.Passes == -1);
	CHECK(player.Step(-1.0) == "middle start end");

	// A loop that starts backwards starts at its end, which it has at time 0 too.
	for (const double start : { 0.0, 1.0 })
	{
		Player fresh;
		fresh.Time = start;
		CHECK(fresh.Step(-0.25) == "end");
		CHECK(fresh.Time == doctest::Approx(0.75));
		CHECK(fresh.Last.Passes == 0);
		CHECK(fresh.Step(-0.75) == "middle start end");
	}
}

TEST_CASE("Animation: a clip that does not loop stops at its ends and passes their events once")
{
	Player player;
	player.Loop = false;
	CHECK(player.Step(0.75) == "start middle");
	CHECK(player.Step(0.75) == "end");
	CHECK(player.Time == 1.0);
	CHECK(player.Step(0.75) == "");
	CHECK(player.Step(-2.0) == "middle start");
	CHECK(player.Time == 0.0);
	CHECK(player.Step(-1.0) == "");
}

TEST_CASE("Animation: a jump fires nothing and a standing clip fires only what it starts on")
{
	Player player;
	CHECK(player.Step(0.0) == "start");
	CHECK(player.Step(0.0) == "");
	player.Time = 0.5; // set from outside: nothing between is passed
	CHECK(player.Step(0.25) == "");

	std::vector<const AnimationMarker*> passed;
	const std::vector<AnimationMarker> single{ { 0.0, "pose" } };
	CHECK(AdvanceClipTime(0.0, single, 3.0, 1.0, true, true, passed).Time == 0.0);
	CHECK(passed.size() == 1);
	passed.clear();
	static_cast<void>(AdvanceClipTime(0.0, single, 0.0, 1.0, true, false, passed));
	CHECK(passed.empty());

	// Speeds that are not numbers move nothing; absurd ones drop events instead of hanging.
	passed.clear();
	CHECK(
		AdvanceClipTime(1.0, Events, 0.25, std::numeric_limits<double>::quiet_NaN(), true, false, passed).Time == 0.25);
	const ClipAdvance huge = AdvanceClipTime(0.001, Events, 0.0, 1e9, true, false, passed);
	CHECK(huge.Overflow);
	CHECK(passed.size() <= MaxEventsPerAdvance);
}
