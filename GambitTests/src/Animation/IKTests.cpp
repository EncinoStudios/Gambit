#include <doctest/doctest.h>

#include "Gambit/Animation/IK.h"
#include "Gambit/Math/Random.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

using namespace Gambit;

namespace
{
	constexpr float Pi = std::numbers::pi_v<float>;

	JointPose At(const glm::vec3& translation, const glm::quat& rotation = { 1.0f, 0.0f, 0.0f, 0.0f })
	{
		return { translation, rotation, glm::vec3(1.0f) };
	}

	glm::quat About(const glm::vec3& axis, float radians)
	{
		return glm::angleAxis(radians, axis);
	}

	// A leg that hangs from (0, 1, 0): two bones of 0.5, the knee bent a little forwards (+Z).
	IKChain Leg(float bend = 0.2f)
	{
		IKChain leg;
		leg.Joints = { At({ 0.0f, 1.0f, 0.0f }, About({ 1, 0, 0 }, -bend)),
			           At({ 0.0f, -0.5f, 0.0f }, About({ 1, 0, 0 }, 2.0f * bend)), At({ 0.0f, -0.5f, 0.0f }) };
		return leg;
	}

	// `count` bones of length 1 along +X.
	IKChain Rope(int count)
	{
		IKChain rope;
		rope.Joints.push_back(At(glm::vec3(0.0f)));
		for (int bone = 0; bone < count; ++bone)
		{
			rope.Joints.push_back(At({ 1.0f, 0.0f, 0.0f }));
		}
		return rope;
	}

	glm::vec3 Position(const IKChain& chain, size_t joint)
	{
		return glm::vec3(ComputeChainMatrices(chain)[joint][3]);
	}

	glm::vec3 End(const IKChain& chain)
	{
		return Position(chain, chain.Joints.size() - 1);
	}

	std::vector<float> Lengths(const IKChain& chain)
	{
		std::vector<float> lengths;
		for (size_t joint = 1; joint < chain.Joints.size(); ++joint)
		{
			lengths.push_back(glm::length(Position(chain, joint) - Position(chain, joint - 1)));
		}
		return lengths;
	}

	void CheckOnlyRotated(const IKChain& solved, const IKChain& original)
	{
		for (size_t joint = 0; joint < solved.Joints.size(); ++joint)
		{
			CHECK(solved.Joints[joint].Translation == original.Joints[joint].Translation);
			CHECK(solved.Joints[joint].Scale == original.Joints[joint].Scale);
			const glm::quat& q = solved.Joints[joint].Rotation;
			CHECK(std::isfinite(q.x + q.y + q.z + q.w));
			CHECK(std::abs(glm::length(q) - 1.0f) < 1e-5f);
		}
	}

	IKChain Solved(const IKChain& pose, const IKChain& rest, const TwoBoneGoal& goal)
	{
		IKChain chain = pose;
		CHECK(SolveTwoBoneIK(chain, rest, goal));
		CheckOnlyRotated(chain, pose);
		return chain;
	}

	glm::vec3 RandomPoint(Random& random, float extent)
	{
		return { random.RangeFloat(-extent, extent), random.RangeFloat(-extent, extent),
			     random.RangeFloat(-extent, extent) };
	}

	// How far apart two poses of a chain are: joints, and points a little off them, which show how they are turned.
	float Apart(const IKChain& a, const IKChain& b)
	{
		const std::vector<glm::mat4> first = ComputeChainMatrices(a);
		const std::vector<glm::mat4> second = ComputeChainMatrices(b);
		float apart = 0.0f;
		for (size_t joint = 0; joint < first.size(); ++joint)
		{
			apart = std::max(apart, glm::length(glm::vec3(first[joint][3] - second[joint][3])));
			for (int axis = 0; axis < 3; ++axis)
			{
				const glm::vec4 point = first[joint][3] + first[joint][axis] * 0.2f;
				apart = std::max(apart, glm::length(glm::vec3(point - second[joint][3] - second[joint][axis] * 0.2f)));
			}
		}
		return apart;
	}

	// The largest jump that the pose `solve(t)` makes while t goes from 0 to 1: what is left of a large step after
	// halving it until its ends are as good as the same t.
	template<typename Solve>
	float LargestJump(const Solve& solve, int steps = 200)
	{
		float largest = 0.0f;
		IKChain last = solve(0.0);
		for (int step = 1; step <= steps; ++step)
		{
			IKChain now = solve(static_cast<double>(step) / steps);
			if (Apart(last, now) > 0.02f)
			{
				double low = static_cast<double>(step - 1) / steps;
				double high = static_cast<double>(step) / steps;
				IKChain before = last;
				IKChain after = now;
				for (int halving = 0; halving < 25; ++halving)
				{
					const double middle = 0.5 * (low + high);
					IKChain between = solve(middle);
					const bool first = Apart(before, between) > Apart(between, after);
					(first ? high : low) = middle;
					(first ? after : before) = std::move(between);
				}
				largest = std::max(largest, Apart(before, after));
			}
			last = std::move(now);
		}
		return largest;
	}
}

TEST_CASE("Animation: two-bone IK reaches every reachable target")
{
	Random random(7);
	const IKChain leg = Leg();
	for (int sample = 0; sample < 500; ++sample)
	{
		const glm::vec3 direction = glm::normalize(RandomPoint(random, 1.0f) + glm::vec3(0.0f, 1e-3f, 0.0f));
		const glm::vec3 target = glm::vec3(0.0f, 1.0f, 0.0f) + direction * random.RangeFloat(0.05f, 0.999f);
		TwoBoneGoal goal;
		goal.Target = target;
		if (sample % 2 == 0)
		{
			goal.Pole = RandomPoint(random, 2.0f);
		}
		const IKChain solved = Solved(leg, leg, goal);
		INFO("target ", target.x, " ", target.y, " ", target.z);
		REQUIRE(glm::length(End(solved) - target) <= 1e-4f);
		CHECK(Lengths(solved)[0] == doctest::Approx(0.5f));
		CHECK(Lengths(solved)[1] == doctest::Approx(0.5f));
	}
}

TEST_CASE("Animation: two-bone IK goes as far as it can, without a jump at the limit")
{
	const IKChain leg = Leg();
	const glm::vec3 root(0.0f, 1.0f, 0.0f);
	const glm::vec3 direction = glm::normalize(glm::vec3(0.3f, -1.0f, 0.4f));
	glm::vec3 last(0.0f);
	glm::vec3 lastKnee(0.0f);
	for (int step = 0; step <= 400; ++step)
	{
		const float distance = 0.9f + 0.0005f * static_cast<float>(step); // across the full length of 1
		TwoBoneGoal goal;
		goal.Target = root + direction * distance;
		const IKChain solved = Solved(leg, leg, goal);
		const glm::vec3 foot = End(solved);
		if (distance > 1.0f)
		{
			CHECK(glm::length(foot - (root + direction)) <= 1e-4f);
		}
		if (step > 0)
		{
			CHECK(glm::length(foot - last) <= 0.0006f);
			// The knee moves fast near the limit (the square root of what is left), but does not jump.
			CHECK(glm::length(Position(solved, 1) - lastKnee) <= 0.025f);
		}
		last = foot;
		lastKnee = Position(solved, 1);
	}
	// Folded as far as bones of unequal length allow.
	IKChain uneven = leg;
	uneven.Joints[2].Translation = { 0.0f, -0.2f, 0.0f };
	TwoBoneGoal goal;
	goal.Target = root + direction * 0.1f;
	CHECK(glm::length(End(Solved(uneven, uneven, goal)) - (root + direction * 0.3f)) <= 1e-4f);
}

TEST_CASE("Animation: the soft limit approaches a straight limb gently")
{
	const IKChain leg = Leg();
	const glm::vec3 root(0.0f, 1.0f, 0.0f);
	float last = 0.0f;
	for (int step = 0; step <= 300; ++step)
	{
		const float distance = 0.5f + 0.005f * static_cast<float>(step);
		TwoBoneGoal goal;
		goal.Target = root + glm::vec3(0.0f, -distance, 0.0f);
		goal.Softness = 0.1f;
		const float reached = glm::length(End(Solved(leg, leg, goal)) - root);
		if (distance <= 0.9f)
		{
			CHECK(reached == doctest::Approx(distance).epsilon(1e-4));
		}
		CHECK(reached <= 1.0f + 1e-5f);
		CHECK(reached >= last - 1e-5f);
		CHECK(reached - last <= (step > 0 ? 0.0051f : 1.0f));
		last = reached;
	}
	CHECK(last > 0.999f);
}

TEST_CASE("Animation: the knee bends towards the pole, else to the side the pose or the rest pose gives")
{
	const glm::vec3 root(0.0f, 1.0f, 0.0f);
	TwoBoneGoal goal;
	goal.Target = { 0.0f, 0.3f, 0.0f };

	// The pose bends forwards (+Z).
	CHECK(Position(Solved(Leg(0.2f), Leg(), goal), 1).z > 0.3f);
	// A straight limb takes the side from the rest pose, bent either way.
	CHECK(Position(Solved(Leg(0.0f), Leg(0.2f), goal), 1).z > 0.3f);
	CHECK(Position(Solved(Leg(0.0f), Leg(-0.2f), goal), 1).z < -0.3f);
	// Straight in both: some side, the same every time.
	const IKChain straight = Solved(Leg(0.0f), Leg(0.0f), goal);
	CHECK(glm::length(End(straight) - goal.Target) <= 1e-4f);
	CHECK(Solved(Leg(0.0f), Leg(0.0f), goal).Joints == straight.Joints);

	for (const glm::vec3 pole :
	     { glm::vec3(1, 0.5f, 0), glm::vec3(-1, 0.5f, 0), glm::vec3(0, 0.5f, -1), glm::vec3(0.5f, 2, 0.5f) })
	{
		goal.Pole = pole;
		const IKChain solved = Solved(Leg(), Leg(), goal);
		const glm::vec3 reach = glm::normalize(goal.Target - root);
		const auto across = [&](const glm::vec3& point) {
			const glm::vec3 offset = point - root;
			return glm::normalize(offset - reach * glm::dot(offset, reach));
		};
		CHECK(glm::dot(across(Position(solved, 1)), across(pole)) > 0.999f);
		CHECK(glm::length(End(solved) - goal.Target) <= 1e-4f);
	}

	// A pole on the line to the target says nothing: the pose's side stays, and passing by it flips nothing suddenly
	// that was not asked for.
	goal.Pole = goal.Target;
	CHECK(Position(Solved(Leg(), Leg(), goal), 1).z > 0.3f);
	goal.Pole = root + (root - goal.Target);
	CHECK(Position(Solved(Leg(), Leg(), goal), 1).z > 0.3f);
	goal.Pole = root;
	CHECK(Position(Solved(Leg(), Leg(), goal), 1).z > 0.3f);
}

TEST_CASE("Animation: a target that jumps does not flip the knee")
{
	const IKChain leg = Leg();
	for (const glm::vec3 target :
	     { glm::vec3(0, 0.2f, 0), glm::vec3(0, 0.6f, 0.7f), glm::vec3(0, 0.6f, -0.7f), glm::vec3(0.6f, 0.5f, 0.1f),
	       glm::vec3(-0.6f, 0.5f, 0.1f), glm::vec3(0, 1.0f, 0.8f) })
	{
		TwoBoneGoal goal;
		goal.Target = target;
		const IKChain solved = Solved(leg, leg, goal);
		// The knee stays in front of the line from hip to foot, turned along with it.
		const glm::vec3 root(0.0f, 1.0f, 0.0f);
		const glm::vec3 reach = glm::normalize(target - root);
		const glm::vec3 knee = Position(solved, 1) - root;
		const glm::vec3 forwards =
			glm::angleAxis(
				std::atan2(glm::length(glm::cross({ 0, -1, 0 }, reach)), -reach.y),
				glm::length(glm::cross({ 0, -1, 0 }, reach)) > 1e-4f ? glm::normalize(glm::cross({ 0, -1, 0 }, reach))
																	 : glm::vec3(1, 0, 0))
			* glm::vec3(0, 0, 1);
		CHECK(glm::dot(knee - reach * glm::dot(knee, reach), forwards) > 0.0f);
	}
}

TEST_CASE("Animation: a limb with a long lower bone does not turn over when its target comes near")
{
	// The target passes the first joint nearer than the limb folds to.
	IKChain leg = Leg();
	leg.Joints[2].Translation = { 0.0f, -0.8f, 0.0f };
	const glm::vec3 root(0.0f, 1.0f, 0.0f);
	for (const bool poled : { false, true })
	{
		const auto solve = [&](double t) {
			TwoBoneGoal goal;
			goal.Target = root + glm::vec3(0.1f, 0.1f, 1.0f - 2.0f * static_cast<float>(t));
			if (poled)
			{
				goal.Pole = root + glm::vec3(2.0f, 1.0f, 0.0f);
			}
			return Solved(leg, leg, goal);
		};
		CHECK(LargestJump(solve) < 0.01f);
	}
}

TEST_CASE("Animation: two-bone IK with uneven scales inside the limb meets its target and does not jump")
{
	Random random(23);
	const auto rotation = [&] {
		return glm::normalize(glm::quat(
			random.RangeFloat(-1.0f, 1.0f), random.RangeFloat(-1.0f, 1.0f), random.RangeFloat(-1.0f, 1.0f),
			random.RangeFloat(-1.0f, 1.0f)));
	};
	const auto limb = [&](float largest) {
		const auto scale = [&] { return random.RangeFloat(1.0f / largest, largest); };
		IKChain chain;
		for (int joint = 0; joint < 3; ++joint)
		{
			const glm::vec3 bone = glm::normalize(RandomPoint(random, 1.0f)) * 0.5f;
			chain.Joints.push_back({ bone, rotation(), { scale(), scale(), scale() } });
		}
		return chain;
	};
	// Where the end is after turning the joints some way: the middle one in the plane that the two bones span, on
	// which it depends how far the limb reaches.
	const auto turned = [&](IKChain chain) {
		JointPose& mid = chain.Joints[1];
		const glm::vec3 lower = mid.Rotation * (mid.Scale * chain.Joints[2].Translation);
		const glm::vec3 axis = glm::normalize(glm::cross(mid.Translation, lower));
		mid.Rotation = glm::normalize(About(axis, random.RangeFloat(-Pi, Pi)) * mid.Rotation);
		chain.Joints[0].Rotation = rotation();
		return End(chain);
	};
	const auto solved = [&](const IKChain& pose, const glm::vec3& target) {
		TwoBoneGoal goal;
		goal.Target = target;
		IKChain chain = pose;
		REQUIRE(SolveTwoBoneIK(chain, pose, goal));
		return chain;
	};
	for (int sample = 0; sample < 200; ++sample)
	{
		const IKChain pose = limb(2.0f);
		const glm::vec3 target = turned(pose);
		INFO("sample ", sample);
		CHECK(glm::length(End(solved(pose, target)) - target) <= 1e-3f);
	}
	for (int sample = 0; sample < 5; ++sample)
	{
		const IKChain pose = limb(1.25f);
		const glm::dvec3 from(turned(pose));
		const glm::dvec3 to(turned(pose));
		INFO("sample ", sample);
		CHECK(LargestJump([&](double t) { return solved(pose, glm::vec3(glm::mix(from, to, t))); }, 50) < 0.02f);
	}
}

TEST_CASE("Animation: two-bone IK with targets at the root, behind, along the bone, and no bone at all")
{
	const IKChain leg = Leg(0.0f);
	const glm::vec3 root(0.0f, 1.0f, 0.0f);
	for (const glm::vec3 target :
	     { root, root + glm::vec3(0, 0.5f, 0), root + glm::vec3(0, -0.5f, 0), root + glm::vec3(0, -3.0f, 0),
	       root + glm::vec3(0, 3.0f, 0), root + glm::vec3(0, -1.0f, 0) })
	{
		TwoBoneGoal goal;
		goal.Target = target;
		const IKChain solved = Solved(leg, Leg(), goal);
		const glm::vec3 offset = target - root;
		const float distance = std::min(glm::length(offset), 1.0f);
		const glm::vec3 reached = distance > 0.0f ? root + glm::normalize(offset) * distance : root;
		CHECK(glm::length(End(solved) - reached) <= 1e-4f);
	}

	TwoBoneGoal goal;
	goal.Target = { 0.2f, 0.4f, 0.0f };
	for (const size_t bone : { size_t{ 1 }, size_t{ 2 } })
	{
		IKChain flat = Leg();
		flat.Joints[bone].Translation = glm::vec3(0.0f);
		const IKChain original = flat;
		CHECK_FALSE(SolveTwoBoneIK(flat, original, goal));
		CHECK(flat.Joints == original.Joints);
	}
	goal.Target.x = std::numeric_limits<float>::quiet_NaN();
	IKChain chain = Leg();
	CHECK_FALSE(SolveTwoBoneIK(chain, chain, goal));
	CHECK(chain.Joints == Leg().Joints);
	goal.Target.x = 0.0f;
	goal.Mid = 2;
	CHECK_FALSE(SolveTwoBoneIK(chain, chain, goal));
}

TEST_CASE("Animation: two-bone IK on scaled characters and scaled joints")
{
	Random random(11);
	const std::vector<glm::mat4> bases{
		glm::scale(glm::mat4(1.0f), { 3.0f, 3.0f, 3.0f }),
		glm::scale(glm::mat4(1.0f), { -1.0f, 1.0f, 1.0f }),
		glm::scale(glm::mat4(1.0f), { 0.5f, 2.0f, 1.0f }),
		glm::translate(glm::mat4(1.0f), { 4, 5, 6 }) * glm::mat4_cast(About({ 0, 1, 0 }, 1.0f))
			* glm::scale(glm::mat4(1.0f), { -2.0f, 0.7f, 1.3f }),
	};
	for (const glm::mat4& base : bases)
	{
		for (const glm::vec3 scale :
		     { glm::vec3(1.0f), glm::vec3(2.0f), glm::vec3(-1.0f, 1.0f, 1.0f), glm::vec3(1.0f, 0.6f, 1.4f) })
		{
			IKChain leg = Leg();
			leg.Base = base;
			leg.Joints[0].Scale = scale;
			// A target the limb can reach: where it is after turning it some way.
			IKChain posed = leg;
			posed.Joints[0].Rotation = glm::normalize(
				About({ 1, 0, 0 }, random.RangeFloat(-0.8f, 0.8f))
				* About({ 0, 0, 1 }, random.RangeFloat(-0.8f, 0.8f)));
			posed.Joints[1].Rotation = About({ 1, 0, 0 }, random.RangeFloat(0.2f, 1.5f));
			// Scales below the first joint make the lengths depend on the angle of the knee.
			posed.Joints[1].Scale = scale;
			leg.Joints[1].Scale = scale;
			TwoBoneGoal goal;
			goal.Target = End(posed);
			const IKChain solved = Solved(leg, leg, goal);
			INFO("scale ", scale.x, " ", scale.y, " ", scale.z, " base ", base[0][0], " ", base[1][1]);
			CHECK(glm::length(End(solved) - goal.Target) <= 1e-4f);
			ChainGoal chainGoal;
			chainGoal.Target = goal.Target;
			chainGoal.Iterations = 100;
			chainGoal.Tolerance = 1e-4f;
			IKChain chain = leg;
			REQUIRE(SolveChainIK(chain, leg, chainGoal));
			// FABRIK counts on bones of fixed length, which joints scaled unevenly inside the chain do not have.
			CheckOnlyRotated(chain, leg);
			if (std::abs(scale.y) == std::abs(scale.x))
			{
				CHECK(glm::length(End(chain) - goal.Target) <= 2e-4f);
			}
		}
	}
	IKChain flat = Leg();
	flat.Base = glm::scale(glm::mat4(1.0f), { 0.0f, 1.0f, 1.0f });
	TwoBoneGoal goal;
	CHECK_FALSE(SolveTwoBoneIK(flat, Leg(), goal));
	CHECK_FALSE(SolveChainIK(flat, Leg(), ChainGoal()));
	CHECK(flat.Joints == Leg().Joints);
}

TEST_CASE("Animation: FABRIK converges, stretches towards what is out of reach, and bends out of a line")
{
	Random random(3);
	const IKChain rope = Rope(4);
	for (int sample = 0; sample < 200; ++sample)
	{
		ChainGoal goal;
		goal.Target = RandomPoint(random, 2.0f);
		goal.Iterations = 50;
		goal.Tolerance = 1e-4f;
		IKChain chain = rope;
		REQUIRE(SolveChainIK(chain, rope, goal));
		CheckOnlyRotated(chain, rope);
		CHECK(glm::length(End(chain) - goal.Target) <= 2e-4f);
		for (const float length : Lengths(chain))
		{
			CHECK(length == doctest::Approx(1.0f));
		}
	}

	ChainGoal goal;
	goal.Target = { 0.0f, 10.0f, 0.0f };
	IKChain chain = rope;
	REQUIRE(SolveChainIK(chain, rope, goal));
	CHECK(glm::length(End(chain) - glm::vec3(0, 4, 0)) <= 1e-4f);

	// Exactly along the straight chain, nearer than its end: it has to fold.
	goal.Target = { 2.0f, 0.0f, 0.0f };
	goal.Iterations = 100;
	chain = rope;
	REQUIRE(SolveChainIK(chain, rope, goal));
	CHECK(glm::length(End(chain) - goal.Target) <= goal.Tolerance);
	// Behind, and at the root.
	for (const glm::vec3 target : { glm::vec3(-3, 0, 0), glm::vec3(0.0f) })
	{
		goal.Target = target;
		chain = rope;
		REQUIRE(SolveChainIK(chain, rope, goal));
		CheckOnlyRotated(chain, rope);
		CHECK(glm::length(End(chain) - target) <= 0.01f);
	}
	// No iterations, a chain of one joint and a chain of length 0 change nothing.
	goal.Iterations = 0;
	goal.Target = { 0.0f, 2.0f, 0.0f };
	chain = rope;
	CHECK(SolveChainIK(chain, rope, goal));
	CHECK(chain.Joints == rope.Joints);
	IKChain one = Rope(0);
	CHECK_FALSE(SolveChainIK(one, one, goal));
	IKChain nothing = Rope(2);
	nothing.Joints[1].Translation = nothing.Joints[2].Translation = glm::vec3(0.0f);
	CHECK_FALSE(SolveChainIK(nothing, nothing, goal));
}

TEST_CASE("Animation: a FABRIK chain does not snap straight where its target goes out of reach")
{
	IKChain rope = Rope(4);
	for (size_t joint = 0; joint < 4; ++joint)
	{
		rope.Joints[joint].Rotation = About({ 0, 0, 1 }, joint % 2 == 0 ? 0.5f : -0.7f);
	}
	const auto solve = [&](double t) {
		ChainGoal goal;
		goal.Target = glm::vec3(0.6f, 0.8f, 0.0f) * static_cast<float>(3.0 + 2.0 * t);
		IKChain chain = rope;
		REQUIRE(SolveChainIK(chain, rope, goal));
		return chain;
	};
	CHECK(LargestJump(solve) < 0.02f);
	CHECK(glm::length(End(solve(1.0)) - glm::vec3(2.4f, 3.2f, 0.0f)) <= 1e-4f);
}

TEST_CASE("Animation: FABRIK keeps every joint within its cone")
{
	Random random(5);
	const IKChain rope = Rope(4);
	const float cone = 30.0f * Pi / 180.0f;
	for (int sample = 0; sample < 100; ++sample)
	{
		ChainGoal goal;
		goal.Target = RandomPoint(random, 4.0f);
		goal.Iterations = 30;
		for (size_t joint = 0; joint < 4; ++joint)
		{
			goal.Limits.push_back({ .Joint = joint, .Cone = cone });
		}
		IKChain chain = rope;
		REQUIRE(SolveChainIK(chain, rope, goal));
		for (size_t joint = 0; joint < 4; ++joint)
		{
			const glm::vec3 bone = chain.Joints[joint].Rotation * glm::vec3(1, 0, 0);
			CHECK(std::acos(std::clamp(bone.x, -1.0f, 1.0f)) <= cone + 1e-4f);
		}
	}
	// A target within the limits is reached; a pose outside them is brought inside even when its end is there.
	ChainGoal goal;
	goal.Target = { 3.2f, 1.6f, 0.0f };
	goal.Iterations = 100;
	for (size_t joint = 0; joint < 4; ++joint)
	{
		goal.Limits.push_back({ .Joint = joint, .Cone = cone });
	}
	IKChain chain = rope;
	REQUIRE(SolveChainIK(chain, rope, goal));
	CHECK(glm::length(End(chain) - goal.Target) <= 1e-2f);
	IKChain bent = rope;
	bent.Joints[1].Rotation = About({ 0, 0, 1 }, 2.0f);
	goal.Target = End(bent);
	goal.Iterations = 0;
	REQUIRE(SolveChainIK(bent, rope, goal));
	CHECK(glm::angle(bent.Joints[1].Rotation) <= cone + 1e-4f);
}

TEST_CASE("Animation: a hinge of a FABRIK chain turns about its axis only, within its angles")
{
	Random random(9);
	const IKChain rope = Rope(3);
	const glm::vec3 axis(0.0f, 0.0f, 1.0f);
	ChainGoal limits;
	limits.Iterations = 40;
	for (size_t joint = 0; joint < 3; ++joint)
	{
		limits.Limits.push_back({ .Joint = joint, .HingeAxis = axis, .MinAngle = -0.2f, .MaxAngle = 1.4f });
	}
	for (int sample = 0; sample < 100; ++sample)
	{
		ChainGoal goal = limits;
		goal.Target = RandomPoint(random, 3.0f);
		IKChain chain = rope;
		REQUIRE(SolveChainIK(chain, rope, goal));
		for (size_t joint = 0; joint < 3; ++joint)
		{
			const glm::quat& q = chain.Joints[joint].Rotation;
			CHECK(std::abs(q.x) <= 1e-6f);
			CHECK(std::abs(q.y) <= 1e-6f);
			const float angle = 2.0f * std::atan2(q.z, q.w);
			CHECK(angle >= -0.2f - 1e-4f);
			CHECK(angle <= 1.4f + 1e-4f);
		}
	}
	// What a pose within the limits reaches is reached.
	for (int sample = 0; sample < 100; ++sample)
	{
		IKChain posed = rope;
		for (size_t joint = 0; joint < 3; ++joint)
		{
			posed.Joints[joint].Rotation = About(axis, random.RangeFloat(-0.2f, 1.4f));
		}
		ChainGoal goal = limits;
		goal.Target = End(posed);
		goal.Iterations = 200;
		IKChain chain = rope;
		REQUIRE(SolveChainIK(chain, rope, goal));
		INFO("target ", goal.Target.x, " ", goal.Target.y);
		CHECK(glm::length(End(chain) - goal.Target) <= 1e-2f);
	}
}

namespace
{
	// A spine of three joints above each other, looking along +Z.
	IKChain Spine()
	{
		IKChain spine;
		spine.Joints = { At({ 0, 1, 0 }), At({ 0, 0.3f, 0 }), At({ 0, 0.3f, 0 }) };
		return spine;
	}

	glm::vec3 Looks(const IKChain& chain)
	{
		return glm::normalize(glm::vec3(ComputeChainMatrices(chain).back()[2]));
	}

	IKChain LookedAt(const LookAtGoal& goal, const IKChain& pose = Spine())
	{
		IKChain chain = pose;
		CHECK(SolveLookAt(chain, goal));
		CheckOnlyRotated(chain, pose);
		return chain;
	}
}

TEST_CASE("Animation: look-at aims the last joint exactly and shares the turn")
{
	LookAtGoal goal;
	goal.Shares = { 0.2f, 0.3f, 0.5f };
	goal.Target = { 2.0f, 2.5f, 2.0f };
	const IKChain solved = LookedAt(goal);
	CHECK(glm::dot(Looks(solved), glm::normalize(goal.Target - End(solved))) > 0.999999f);
	const float total = std::acos(Looks(solved).z);
	CHECK(glm::angle(solved.Joints[0].Rotation) == doctest::Approx(0.2f * total).epsilon(0.05));
	CHECK(glm::angle(solved.Joints[1].Rotation) == doctest::Approx(0.3f * total).epsilon(0.05));
	CHECK(glm::angle(solved.Joints[2].Rotation) == doctest::Approx(0.5f * total).epsilon(0.05));
	// The head stays level.
	CHECK(std::abs(glm::vec3(ComputeChainMatrices(solved).back()[0]).y) < 1e-5f);

	// The last share completes the turn, also when it is not the joint that looks.
	goal.Shares = { 1.0f, 1.0f, 0.0f };
	const IKChain below = LookedAt(goal);
	CHECK(below.Joints[2].Rotation == Spine().Joints[2].Rotation);
	CHECK(glm::dot(Looks(below), glm::normalize(goal.Target - End(below))) > 0.999999f);
}

TEST_CASE("Animation: look-at turns no further than its maximum angle, and copes with odd targets")
{
	LookAtGoal goal;
	goal.Shares = { 0.0f, 0.0f, 1.0f };
	goal.MaxAngle = 0.5f;
	for (const glm::vec3 target :
	     { glm::vec3(5, 1.6f, 0), glm::vec3(5, 1.6f, -1), glm::vec3(0, 9, 0), glm::vec3(0, -9, 0) })
	{
		goal.Target = target;
		const IKChain solved = LookedAt(goal);
		CHECK(std::acos(std::clamp(Looks(solved).z, -1.0f, 1.0f)) == doctest::Approx(0.5f).epsilon(1e-4));
	}
	// Straight behind there is no side to turn to (D-147).
	goal.Target = { 0.0f, 1.6f, -5.0f };
	CHECK(Looks(LookedAt(goal)).z == doctest::Approx(1.0f));
	goal.MaxAngle = Pi;
	for (const glm::vec3 target : { glm::vec3(0, 1.6f, -5), glm::vec3(0, 9, 0), glm::vec3(0, -9, 0) })
	{
		goal.Target = target;
		const IKChain solved = LookedAt(goal);
		CHECK(glm::dot(Looks(solved), glm::normalize(target - End(solved))) > 0.99999f);
	}
	// At the eye there is nothing to look at.
	goal.Target = End(Spine());
	CHECK(LookedAt(goal).Joints == Spine().Joints);

	// Scaled characters: the direction in the world is right as well, as directions stretch like positions.
	IKChain mirrored = Spine();
	mirrored.Base = glm::scale(glm::mat4(1.0f), { -2.0f, 0.5f, 1.0f });
	mirrored.Joints[1].Scale = { 1.0f, 3.0f, 0.5f };
	goal.Target = { 3.0f, 2.0f, 1.0f };
	const IKChain solved = LookedAt(goal, mirrored);
	CHECK(glm::dot(Looks(solved), glm::normalize(goal.Target - End(solved))) > 0.9999f);

	IKChain chain = Spine();
	goal.Shares = { 0.0f, -1.0f, 0.0f };
	CHECK_FALSE(SolveLookAt(chain, goal));
	goal.Shares = { 0.0f, 0.0f, 1.0f };
	goal.Forward = glm::vec3(0.0f);
	CHECK_FALSE(SolveLookAt(chain, goal));
	goal.Forward = { 0.0f, 0.0f, 1.0f };
	goal.Target.y = std::numeric_limits<float>::infinity();
	CHECK_FALSE(SolveLookAt(chain, goal));
	CHECK(chain.Joints == Spine().Joints);
}

TEST_CASE("Animation: a target that goes all around a head never throws it from one side to the other")
{
	for (const float maximum : { 0.5f, Pi / 2.0f })
	{
		for (const float height : { 1.6f, 1.7f, 2.4f })
		{
			const auto solve = [&](double t) {
				const float angle = 2.0f * Pi * static_cast<float>(t);
				LookAtGoal goal;
				goal.Shares = { 0.0f, 0.4f, 1.0f };
				goal.MaxAngle = maximum;
				goal.Target = { 3.0f * std::sin(angle), height, 3.0f * std::cos(angle) };
				return LookedAt(goal);
			};
			INFO("maximum ", maximum, ", height ", height);
			CHECK(LargestJump(solve) < 0.01f);
			// It follows as far as it may, and beyond that it stays there for a while.
			CHECK(std::acos(Looks(solve(0.25)).z) > 0.95f * maximum);
			CHECK(std::acos(Looks(solve(0.5)).z) < 0.3f * maximum);
		}
	}
	// Nor does one that goes over it and below it, along the up of the pose.
	const auto over = [&](double t) {
		const float angle = 2.0f * Pi * static_cast<float>(t);
		LookAtGoal goal;
		goal.Shares = { 0.0f, 0.4f, 1.0f };
		goal.Target = { 0.0f, 1.6f + 3.0f * std::sin(angle), 3.0f * std::cos(angle) };
		return LookedAt(goal);
	};
	CHECK(LargestJump(over) < 0.01f);
}

TEST_CASE("Animation: the end of a limb takes the world rotation asked for")
{
	const glm::quat wanted = glm::normalize(glm::quat(0.8f, 0.2f, -0.3f, 0.4f));
	for (const glm::vec3 scale :
	     { glm::vec3(1.0f), glm::vec3(2.0f), glm::vec3(-1.0f, 1.0f, 1.0f), glm::vec3(-3.0f, -3.0f, -3.0f) })
	{
		const glm::mat4 world = glm::mat4_cast(About({ 0, 1, 0 }, 2.0f)) * glm::scale(glm::mat4(1.0f), scale);
		IKChain leg = Leg();
		leg.Base = glm::mat4_cast(About({ 1, 0, 0 }, 0.3f));
		SetJointWorldRotation(leg, 2, glm::mat3(world), wanted);
		glm::vec3 translation(0.0f);
		glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
		glm::vec3 size(1.0f);
		REQUIRE(DecomposeTransform(world * ComputeChainMatrices(leg)[2], translation, rotation, size));
		CHECK(std::abs(glm::dot(rotation, wanted)) > 0.99999f);
	}
	IKChain flat = Leg();
	flat.Joints[2].Scale.y = 0.0f;
	SetJointWorldRotation(flat, 2, glm::mat3(1.0f), wanted);
	CHECK(flat.Joints[2].Rotation == Leg().Joints[2].Rotation);
}

TEST_CASE("Animation: weights blend the solved rotations with the pose")
{
	const IKChain pose = Leg();
	IKChain solved = pose;
	solved.Joints[0].Rotation = About({ 1, 0, 0 }, 1.0f);
	const std::vector<JointPose> full = solved.Joints;

	std::vector<JointPose> blended = full;
	BlendRotations(blended, pose.Joints, 0.0f);
	CHECK(blended == pose.Joints);
	blended = full;
	BlendRotations(blended, pose.Joints, 1.0f);
	CHECK(blended == full);
	blended = full;
	BlendRotations(blended, pose.Joints, 0.5f);
	CHECK(glm::angle(blended[0].Rotation) == doctest::Approx(0.4f).epsilon(1e-4)); // half way from -0.2 to 1
	CHECK(blended[1].Rotation == pose.Joints[1].Rotation);
}
