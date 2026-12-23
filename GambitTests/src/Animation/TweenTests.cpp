#include <doctest/doctest.h>

#include "Animation/AnimationTestSupport.h"

#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Animation/Easing.h"
#include "Gambit/Animation/Tween.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// An animated test world with a plain entity to tween, stepped a quarter second at a time.
	struct TweenScene : AnimationScene
	{
		Entity Box = Scene->CreateEntity("Box");

		TweenScene() { Box.AddComponent<TransformComponent>(); }

		[[nodiscard]] glm::vec3 Translation() { return Box.GetComponent<TransformComponent>().Translation; }

		void Tween(TweenTrack track)
		{
			const Result<void> added = AddTween(Box, std::move(track));
			const std::string problem = added.HasValue() ? std::string() : added.GetError().Message;
			REQUIRE_MESSAGE(added.HasValue(), problem);
		}

		[[nodiscard]] size_t Tracks() { return Box.GetComponent<TweenComponent>().Tracks.size(); }
	};

	TweenTrack Track(std::string field, std::vector<double> to, float duration = 1.0f)
	{
		TweenTrack track;
		track.Field = std::move(field);
		track.To = std::move(to);
		track.Duration = duration;
		return track;
	}
}

TEST_CASE("Animation: easing curves have their closed forms")
{
	const auto check = [](TweenEasing easing, double t, double expected) {
		INFO(ToString(easing), " at ", t);
		CHECK(Ease(easing, t) == doctest::Approx(expected).epsilon(1e-6));
	};
	check(TweenEasing::Linear, 0.3, 0.3);
	check(TweenEasing::QuadIn, 0.5, 0.25);
	check(TweenEasing::QuadOut, 0.5, 0.75);
	check(TweenEasing::QuadInOut, 0.75, 0.875);
	check(TweenEasing::CubicIn, 0.5, 0.125);
	check(TweenEasing::CubicOut, 0.5, 0.875);
	check(TweenEasing::CubicInOut, 0.25, 0.0625);
	check(TweenEasing::SineIn, 0.5, 1.0 - std::numbers::sqrt2 / 2.0);
	check(TweenEasing::SineOut, 0.5, std::numbers::sqrt2 / 2.0);
	check(TweenEasing::SineInOut, 0.25, (1.0 - std::numbers::sqrt2 / 2.0) / 2.0);
	check(TweenEasing::ExpoIn, 0.5, 1.0 / 32.0);
	check(TweenEasing::ExpoOut, 0.5, 31.0 / 32.0);
	check(TweenEasing::ExpoInOut, 0.25, 1.0 / 64.0);
	// (s + 1) t^3 - s t^2 with s = 1.70158.
	check(TweenEasing::BackIn, 0.5, 2.70158 / 8.0 - 1.70158 / 4.0);
	check(TweenEasing::BackOut, 0.5, 1.0 - (2.70158 / 8.0 - 1.70158 / 4.0));
	check(TweenEasing::ElasticOut, 0.5, std::sin(4.25 * 2.0 * std::numbers::pi / 3.0) / 32.0 + 1.0);
	check(TweenEasing::BounceOut, 0.5, 7.5625 * std::pow(0.5 - 1.5 / 2.75, 2.0) + 0.75);
	check(TweenEasing::BounceIn, 0.5, 1.0 - (7.5625 * std::pow(0.5 - 1.5 / 2.75, 2.0) + 0.75));
}

TEST_CASE("Animation: every easing starts at 0, ends at 1 and In, Out and InOut mirror each other")
{
	REQUIRE(GetTweenEasings().size() == 22);
	for (const TweenEasing easing : GetTweenEasings())
	{
		INFO(ToString(easing));
		CHECK(ParseTweenEasing(ToString(easing)) == easing);
		CHECK(Ease(easing, -1.0) == 0.0);
		CHECK(Ease(easing, 0.0) == 0.0);
		CHECK(Ease(easing, 1.0) == 1.0);
		CHECK(Ease(easing, 2.0) == 1.0);
		// Continuous where the formulas meet and at the ends.
		for (const double t : { 1e-7, 0.5 - 1e-7, 1.0 - 1e-7 })
		{
			CHECK(Ease(easing, t) == doctest::Approx(Ease(easing, t + 2e-8)).epsilon(1e-3));
		}
		CHECK(std::abs(Ease(easing, 1e-7)) < 2e-3);
		CHECK(std::abs(Ease(easing, 1.0 - 1e-7) - 1.0) < 2e-3);
	}
	CHECK_FALSE(ParseTweenEasing("Quad").has_value());
	const auto families = { std::pair{ TweenEasing::QuadIn, TweenEasing::QuadOut },
		                    std::pair{ TweenEasing::CubicIn, TweenEasing::CubicOut },
		                    std::pair{ TweenEasing::SineIn, TweenEasing::SineOut },
		                    std::pair{ TweenEasing::ExpoIn, TweenEasing::ExpoOut },
		                    std::pair{ TweenEasing::BackIn, TweenEasing::BackOut },
		                    std::pair{ TweenEasing::ElasticIn, TweenEasing::ElasticOut },
		                    std::pair{ TweenEasing::BounceIn, TweenEasing::BounceOut } };
	for (const auto& [in, out] : families)
	{
		INFO(ToString(in));
		for (double t = 0.05; t < 1.0; t += 0.05)
		{
			CHECK(Ease(out, t) == doctest::Approx(1.0 - Ease(in, 1.0 - t)).epsilon(1e-6));
		}
	}
}

TEST_CASE("Animation: a tween moves a value from what it was, writes its target exactly and says so")
{
	TweenScene scene;
	scene.Box.GetComponent<TransformComponent>().Translation = { 1.0f, 2.0f, 3.0f };
	scene.Tween(Track("Transform.Translation", { 5.0, 2.0, -0.1 }));
	// Making it changes nothing yet.
	CHECK(scene.Translation() == glm::vec3(1.0f, 2.0f, 3.0f));
	scene.Step();
	CHECK(scene.Translation().x == doctest::Approx(2.0f));
	CHECK(scene.Translation().z == doctest::Approx(3.0f - 3.1f / 4.0f));
	scene.Step(2);
	CHECK(scene.Translation().x == doctest::Approx(4.0f));
	CHECK(scene.Scene->Events<TweenFinishedEvent>().ViewCurrent().empty());
	scene.Step();
	CHECK(scene.Translation() == glm::vec3(5.0f, 2.0f, -0.1f));
	CHECK(scene.Tracks() == 0);
	const auto finished = scene.Scene->Events<TweenFinishedEvent>().ViewCurrent();
	REQUIRE(finished.size() == 1);
	CHECK(finished.front().Entity == scene.Box.GetUUID());
	CHECK(finished.front().Field == "Transform.Translation");
}

TEST_CASE("Animation: a tween with steps that do not add up exactly still ends on time")
{
	TweenScene scene;
	scene.Tween(Track("Transform.Translation.y", { 1.0 }, 1.0f));
	scene.Step(59, 1.0f / 60.0f);
	CHECK(scene.Tracks() == 1);
	CHECK(scene.Translation().y == doctest::Approx(59.0f / 60.0f));
	scene.Step(1, 1.0f / 60.0f);
	CHECK(scene.Tracks() == 0);
	CHECK(scene.Translation() == glm::vec3(0.0f, 1.0f, 0.0f));
}

TEST_CASE("Animation: tweens wait, loop and go back and forth")
{
	TweenScene scene;
	TweenTrack delayed = Track("Transform.Translation.x", { 4.0 });
	delayed.Delay = 0.5f;
	delayed.From = { 2.0 };
	scene.Tween(delayed);
	TweenTrack loop = Track("Transform.Translation.y", { 4.0 });
	loop.Mode = TweenMode::Loop;
	scene.Tween(loop);
	TweenTrack swing = Track("Transform.Translation.z", { 4.0 });
	swing.Mode = TweenMode::PingPong;
	scene.Tween(swing);

	std::vector<glm::vec3> seen;
	for (int tick = 0; tick < 10; ++tick)
	{
		scene.Step();
		seen.push_back(scene.Translation());
	}
	const std::vector<float> x{ 0, 0, 3.0f, 2.5f + 1.0f, 4, 4, 4, 4, 4, 4 };
	const std::vector<float> y{ 1, 2, 3, 0, 1, 2, 3, 0, 1, 2 };
	const std::vector<float> z{ 1, 2, 3, 4, 3, 2, 1, 0, 1, 2 };
	// The delayed one holds nothing back until it starts, then goes from its From.
	CHECK(seen[0].x == 0.0f);
	CHECK(seen[1].x == 0.0f);
	for (size_t tick = 2; tick < 10; ++tick)
	{
		CAPTURE(tick);
		CHECK(seen[tick].x == doctest::Approx(std::min(2.0f + 0.5f * static_cast<float>(tick - 1), 4.0f)));
	}
	for (size_t tick = 0; tick < 10; ++tick)
	{
		CAPTURE(tick);
		CHECK(seen[tick].y == doctest::Approx(y[tick]));
		CHECK(seen[tick].z == doctest::Approx(z[tick]));
	}
	CHECK(scene.Tracks() == 2);
}

TEST_CASE("Animation: a tween that runs for a day keeps its pace")
{
	TweenScene scene;
	TweenTrack track = Track("Transform.Translation.x", { 100'000.0 }, 100'000.0f);
	track.From = { 0.0 };
	track.Elapsed = 50'000.0; // a float would hold such a time only to 1/256 of a second
	scene.Tween(track);
	scene.Step(6000, 1.0f / 60.0f);
	CHECK(scene.Translation().x == doctest::Approx(50'100.0f).epsilon(1e-6));

	// One that waits longer than that does not lose the ticks in between.
	TweenTrack waiting = Track("Transform.Translation.y", { 1.0 }, 1.0f);
	waiting.Delay = 1'000'000.0f;
	waiting.Elapsed = 999'999.0;
	scene.Tween(waiting);
	scene.Step(59, 1.0f / 60.0f);
	CHECK(scene.Translation().y == 0.0f);
	scene.Step(61, 1.0f / 60.0f);
	CHECK(scene.Translation().y == 1.0f);
}

TEST_CASE("Animation: rotations tween along the shorter arc, also past their end")
{
	TweenScene scene;
	const glm::vec3 up(0.0f, 1.0f, 0.0f);
	const glm::quat to = Turned(up, 90.0f);
	// Negated: the same rotation, which must not send the tween the long way.
	scene.Tween(Track("Transform.Rotation", { -to.x, -to.y, -to.z, -to.w }));
	scene.Step(2);
	CHECK(SameRotation(scene.Box.GetComponent<TransformComponent>().Rotation, Turned(up, 45.0f)));
	scene.Step(2);
	CHECK(SameRotation(scene.Box.GetComponent<TransformComponent>().Rotation, to));

	TweenTrack overshoot = Track("Transform.Rotation", { 0.0, 0.0, 0.0, 1.0 });
	overshoot.Easing = TweenEasing::BackOut;
	scene.Tween(overshoot);
	scene.Step(2);
	const double eased = 1.0 - (2.70158 / 8.0 - 1.70158 / 4.0);
	REQUIRE(eased > 1.0);
	CHECK(SameRotation(
		scene.Box.GetComponent<TransformComponent>().Rotation, Turned(up, static_cast<float>(90.0 * (1.0 - eased)))));
}

TEST_CASE("Animation: tweens reach into structs, arrays and integers")
{
	TweenScene scene;
	scene.Play("walk");
	TweenTrack weight = Track("Animator.Layers.1.Weight", { 0.0 }, 0.5f);
	REQUIRE(AddTween(scene.Animator, weight).HasValue());
	scene.Step();
	CHECK(scene.Layer().Weight == doctest::Approx(0.5f));
	scene.Step();
	CHECK(scene.Layer().Weight == 0.0f);

	scene.Box.AddComponent<MeshRendererComponent>();
	scene.Tween(Track("MeshRenderer.SubmeshIndex", { 10.0 }));
	scene.Step();
	CHECK(scene.Box.GetComponent<MeshRendererComponent>().SubmeshIndex == 2); // 1.75, rounded
	scene.Step(3);
	CHECK(scene.Box.GetComponent<MeshRendererComponent>().SubmeshIndex == 10);
	CHECK_FALSE(AddTween(scene.Animator, Track("Animator.Layers.Weight", { 0.0 })).HasValue());
	CHECK_FALSE(AddTween(scene.Animator, Track("Animator.Layers.7.Weight", { 0.0 })).HasValue());
}

TEST_CASE("Animation: a new tween of a field replaces the old one and continues from where it is")
{
	TweenScene scene;
	scene.Tween(Track("Transform.Translation", { 4.0, 0.0, 0.0 }));
	scene.Step(2);
	scene.Tween(Track("Transform.Translation", { 0.0, 0.0, 0.0 }));
	CHECK(scene.Tracks() == 1);
	scene.Step(2);
	CHECK(scene.Translation().x == doctest::Approx(1.0f));
	// Without a duration the target is there at the next tick.
	scene.Tween(Track("Transform.Scale", { 2.0, 2.0, 2.0 }, 0.0f));
	scene.Step();
	CHECK(scene.Box.GetComponent<TransformComponent>().Scale == glm::vec3(2.0f));
}

TEST_CASE("Animation: a tween that cannot be is refused where it is made")
{
	TweenScene scene;
	const auto refuse = [&](TweenTrack track, std::string_view expected) {
		const Result<void> added = AddTween(scene.Box, std::move(track));
		REQUIRE_FALSE(added.HasValue());
		INFO(added.GetError().Message);
		CHECK(added.GetError().Message.find(expected) != std::string::npos);
	};
	refuse(Track("Translation", { 1.0 }), "Component.Field");
	refuse(Track("Transfrom.Translation", { 1.0, 1.0, 1.0 }), "no component 'Transfrom'");
	refuse(Track("Camera.Priority", { 1.0 }), "has no component 'Camera'");
	refuse(Track("Transform.Position", { 1.0, 1.0, 1.0 }), "no field 'Position'");
	refuse(Track("Transform.Translation", { 1.0 }), "takes 3 numbers");
	refuse(Track("Transform.Translation.w", { 1.0 }), "no part 'w'");
	refuse(Track("Transform.Rotation.x", { 1.0 }), "no part 'x'");
	refuse(Track("Transform.Rotation", { 0.0, 0.0, 0.0, 0.0 }), "zero quaternions");
	refuse(Track("Transform.Translation", { 1.0, std::nan(""), 1.0 }), "finite");
	refuse(Track("Transform.Translation", { 1.0, 1e300, 1.0 }), "too large");
	refuse(Track("Transform.Translation", { 1.0, 1.0, 1.0 }, -1.0f), "not negative");
	TweenTrack forever = Track("Transform.Translation", { 1.0, 1.0, 1.0 }, 0.0f);
	forever.Mode = TweenMode::Loop;
	refuse(forever, "needs a duration");
	scene.Box.AddComponent<MeshRendererComponent>();
	refuse(Track("MeshRenderer.CastShadows", { 1.0 }), "cannot be tweened");
	refuse(Track("Relationship.Parent", { 1.0 }), "can be written");
	refuse(Track("Tween.Tracks", { 1.0 }), "has no component 'Tween'");
	CHECK_FALSE(scene.Box.HasComponent<TweenComponent>());
}

TEST_CASE("Animation: a tween edited by hand into one that cannot be is reported and dropped")
{
	TweenScene scene;
	TweenTrack broken = Track("Transform.Nothing", { 1.0 });
	scene.Box.AddComponent<TweenComponent>().Tracks = { broken };
	scene.Step();
	CHECK(scene.Tracks() == 0);
	CHECK(scene.Scene->Events<TweenFinishedEvent>().ViewCurrent().empty());
	const AnimationWorld* animation = AnimationWorld::Find(*scene.Scene);
	REQUIRE(animation != nullptr);
	const auto problems = animation->GetProblems();
	REQUIRE(problems.size() == 1);
	CHECK(problems[0].find("Nothing") != std::string::npos);
}

TEST_CASE("Animation: tweens stand still in edit mode, and a copied world goes on as the original does")
{
	TweenScene scene;
	TweenTrack track = Track("Transform.Translation", { 4.0, 8.0, 0.0 }, 2.0f);
	track.Easing = TweenEasing::ElasticOut;
	scene.Tween(track);
	scene.Step(1, 0.25f, SimulationMode::Edit);
	CHECK(scene.Translation() == glm::vec3(0.0f));
	scene.Step(3);

	const Scope<World> copy = World::Copy(*scene.Scene);
	scene.Start(*copy);
	CHECK(copy->ComputeStateHash() == scene.Scene->ComputeStateHash());
	for (int tick = 0; tick < 8; ++tick)
	{
		scene.Step();
		copy->Tick(TimeStep(0.25f), SimulationMode::Play);
		CHECK(copy->ComputeStateHash() == scene.Scene->ComputeStateHash());
	}
	CHECK(scene.Translation() == glm::vec3(4.0f, 8.0f, 0.0f));
}

TEST_CASE("Animation: rotations of a tween need not have unit length")
{
	for (const double length : { 1e-30, 0.5, 1e30 })
	{
		TweenScene scene;
		REQUIRE(AddTween(scene.Box, Track("Transform.Rotation", { 0.0, length, 0.0, length }, 0.25f)).HasValue());
		scene.Step(1);
		CHECK(SameRotation(
			scene.Box.GetComponent<TransformComponent>().Rotation, Turned(glm::vec3(0.0f, 1.0f, 0.0f), 90.0f)));
	}
}

TEST_CASE("Animation: any number in a tween leaves a value that can be used")
{
	constexpr float Max = std::numeric_limits<float>::max();
	TweenScene scene;
	for (const double number : { 1e-30, 1e-3, 1.0, 1e18, static_cast<double>(Max), -static_cast<double>(Max) })
	{
		for (const TweenMode mode : { TweenMode::Once, TweenMode::Loop, TweenMode::PingPong })
		{
			for (const double elapsed : { 0.0, 1e9, 1e300 })
			{
				CAPTURE(number);
				CAPTURE(elapsed);
				TweenTrack move = Track("Transform.Translation", { number, -number, 1.0 }, 0.3f);
				move.From = { -number, number, 0.0 };
				move.Easing = TweenEasing::BackInOut; // overshoots
				move.Mode = mode;
				move.Elapsed = elapsed;
				REQUIRE(AddTween(scene.Box, move).HasValue());
				TweenTrack turn = Track("Transform.Rotation", { number, 0.0, 0.0, 1.0 }, 0.3f);
				turn.Easing = TweenEasing::BackInOut;
				turn.Mode = mode;
				turn.Elapsed = elapsed;
				REQUIRE(AddTween(scene.Box, turn).HasValue());
				scene.Step(1);
				const TransformComponent& box = scene.Box.GetComponent<TransformComponent>();
				for (int axis = 0; axis < 3; ++axis)
				{
					CHECK(std::isfinite(box.Translation[axis]));
				}
				CHECK(glm::length(box.Rotation) == doctest::Approx(1.0f));
			}
		}
	}

	// Of a time that a double holds only to whole periods, what is left is still a time within one.
	for (const TweenMode mode : { TweenMode::Loop, TweenMode::PingPong })
	{
		for (const double elapsed : { 1e15, 1e17, 1e300 })
		{
			CAPTURE(elapsed);
			TweenScene late;
			TweenTrack move = Track("Transform.Translation.x", { 1.0 }, 0.3f);
			move.From = { 0.0 };
			move.Mode = mode;
			move.Elapsed = elapsed;
			late.Tween(move);
			late.Step(2);
			REQUIRE(late.Tracks() == 1); // one with an impossible time is dropped
			const double left = late.Box.GetComponent<TweenComponent>().Tracks[0].Elapsed;
			CHECK(left >= 0.0);
			CHECK(left <= 0.6);
			CHECK(late.Translation().x >= 0.0f);
			CHECK(late.Translation().x <= 1.0f);
		}
	}
}
