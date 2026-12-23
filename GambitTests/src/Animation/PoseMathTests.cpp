#include <doctest/doctest.h>

#include "TestSupport.h"

#include "Gambit/Animation/PoseMath.h"
#include "Gambit/Core/Assert.h"

#include <array>
#include <cmath>
#include <numbers>

using namespace Gambit;

namespace
{
	glm::quat RotationZ(float degrees)
	{
		const float half = degrees * std::numbers::pi_v<float> / 360.0f;
		return { std::cos(half), 0.0f, 0.0f, std::sin(half) };
	}

	// The angle of a rotation about Z in degrees (for rotations that are about Z).
	float AngleZ(const glm::quat& q)
	{
		const float sign = q.w < 0.0f ? -1.0f : 1.0f;
		return 2.0f * std::atan2(sign * q.z, sign * q.w) * 180.0f / std::numbers::pi_v<float>;
	}

	AnimationCurve Curve(Interpolation mode, uint32_t width, std::vector<float> times, std::vector<float> values)
	{
		return { mode, width, std::move(times), std::move(values) };
	}

	std::vector<float> Quats(std::initializer_list<glm::quat> rotations)
	{
		std::vector<float> values;
		for (const glm::quat& q : rotations)
		{
			values.insert(values.end(), { q.x, q.y, q.z, q.w });
		}
		return values;
	}

	float SampleOne(const AnimationCurve& curve, double time)
	{
		std::array<float, 1> value{};
		curve.Sample(time, value);
		return value[0];
	}

	// A chain root -> mid -> tip with a second child "side" of root.
	Skeleton MakeSkeleton()
	{
		std::vector<SkeletonJoint> joints(4);
		joints[0].Name = "root";
		joints[1].Name = "mid";
		joints[1].Parent = 0;
		joints[2].Name = "tip";
		joints[2].Parent = 1;
		joints[3].Name = "side";
		joints[3].Parent = 0;
		for (size_t joint = 1; joint < joints.size(); ++joint)
		{
			joints[joint].Rest.Translation = { 0.0f, 1.0f, 0.0f };
		}
		return Skeleton(std::move(joints));
	}

	PoseSample Single(const glm::vec3& translation, const glm::quat& rotation, const glm::vec3& scale)
	{
		PoseSample sample;
		sample.Reset(1);
		sample.Values[0] = { translation, rotation, scale };
		sample.Coverage[0] = { 1.0f, 1.0f, 1.0f };
		return sample;
	}
}

TEST_CASE("Animation: linear keys interpolate, clamp outside and hit edge keys exactly")
{
	// First key later than 0: everything before it is the first value.
	const AnimationCurve curve = Curve(Interpolation::Linear, 1, { 0.5f, 1.0f, 2.0f }, { 10.0f, 20.0f, 0.0f });
	REQUIRE(curve.Validate().HasValue());
	CHECK(SampleOne(curve, -1.0) == 10.0f);
	CHECK(SampleOne(curve, 0.0) == 10.0f);
	CHECK(SampleOne(curve, 0.5) == 10.0f);
	CHECK(SampleOne(curve, 0.75) == 15.0f);
	CHECK(SampleOne(curve, 1.0) == 20.0f);
	CHECK(SampleOne(curve, 1.5) == 10.0f);
	CHECK(SampleOne(curve, 2.0) == 0.0f);
	CHECK(SampleOne(curve, 7.0) == 0.0f);

	const AnimationCurve single = Curve(Interpolation::Linear, 1, { 0.25f }, { 4.0f });
	CHECK(SampleOne(single, 0.0) == 4.0f);
	CHECK(SampleOne(single, 9.0) == 4.0f);

	CHECK_FALSE(Curve(Interpolation::Linear, 1, { 1.0f, 1.0f }, { 0.0f, 1.0f }).Validate().HasValue());
	CHECK_FALSE(Curve(Interpolation::Linear, 1, { 1.0f, 0.5f }, { 0.0f, 1.0f }).Validate().HasValue());
	CHECK_FALSE(Curve(Interpolation::Linear, 1, { 0.0f }, { 0.0f, 1.0f }).Validate().HasValue());
}

TEST_CASE("Animation: step keys hold their value until the next key")
{
	const AnimationCurve curve = Curve(Interpolation::Step, 1, { 0.0f, 1.0f, 2.0f }, { 1.0f, 2.0f, 3.0f });
	CHECK(SampleOne(curve, 0.999) == 1.0f);
	CHECK(SampleOne(curve, 1.0) == 2.0f);
	CHECK(SampleOne(curve, 1.999) == 2.0f);
	CHECK(SampleOne(curve, 2.0) == 3.0f);
}

TEST_CASE("Animation: cubic splines scale their tangents by the length of the interval")
{
	// Keys at 0 and 4 with values 1 and 3, out-tangent 2 per second, in-tangent -1 per second. The Hermite polynomial
	// with tangents times the interval (8 and -4):
	const AnimationCurve curve =
		Curve(Interpolation::CubicSpline, 1, { 0.0f, 4.0f }, { 9.0f, 1.0f, 2.0f, -1.0f, 3.0f, 9.0f });
	for (const double time : { 0.0, 0.5, 1.0, 2.0, 3.0, 4.0 })
	{
		const double s = time / 4.0;
		const double expected = 1.0 * (2 * s * s * s - 3 * s * s + 1) + 8.0 * (s * s * s - 2 * s * s + s)
			+ 3.0 * (-2 * s * s * s + 3 * s * s) - 4.0 * (s * s * s - s * s);
		CAPTURE(time);
		CHECK(SampleOne(curve, time) == doctest::Approx(expected));
	}
	// At the middle: 2 + (8 - (-4)) / 8.
	CHECK(SampleOne(curve, 2.0) == doctest::Approx(3.5));
}

TEST_CASE("Animation: rotations between the keys of a cubic spline have unit length")
{
	const glm::quat none{ 0.0f, 0.0f, 0.0f, 0.0f };
	const AnimationCurve curve = Curve(
		Interpolation::CubicSpline, 4, { 0.0f, 1.0f },
		Quats({ none, RotationZ(0.0f), none, none, RotationZ(150.0f), none }));
	for (const double time : { 0.0, 0.25, 0.5, 0.75, 1.0 })
	{
		CAPTURE(time);
		CHECK(glm::length(curve.SampleRotation(time)) == doctest::Approx(1.0f));
	}
	CHECK(AngleZ(curve.SampleRotation(0.5)) == doctest::Approx(75.0f).epsilon(1e-4));
}

TEST_CASE("Animation: rotation keys turn evenly along the shorter arc whatever their sign")
{
	const glm::quat a = RotationZ(10.0f);
	const glm::quat b = RotationZ(130.0f);
	const glm::quat minusB{ -b.w, -b.x, -b.y, -b.z };
	for (const glm::quat& end : { b, minusB })
	{
		const AnimationCurve curve = Curve(Interpolation::Linear, 4, { 0.0f, 1.0f }, Quats({ a, end }));
		CHECK(AngleZ(curve.SampleRotation(0.25)) == doctest::Approx(40.0f).epsilon(1e-4));
		CHECK(AngleZ(curve.SampleRotation(0.5)) == doctest::Approx(70.0f).epsilon(1e-4));
		CHECK(AngleZ(curve.SampleRotation(1.0)) == doctest::Approx(130.0f).epsilon(1e-4));
	}
}

TEST_CASE("Animation: override layers move towards their value by weight, mask and coverage")
{
	std::array<JointPose, 1> pose{ JointPose{ { 2.0f, 0.0f, 0.0f }, RotationZ(0.0f), glm::vec3(1.0f) } };
	const PoseSample sample = Single({ 6.0f, 0.0f, 0.0f }, RotationZ(80.0f), glm::vec3(3.0f));
	const std::array<float, 1> mask{ 0.5f };
	ApplyLayer(pose, sample, AnimationBlendMode::Override, 0.5f, mask);
	CHECK(pose[0].Translation.x == doctest::Approx(3.0f));
	CHECK(AngleZ(pose[0].Rotation) == doctest::Approx(20.0f).epsilon(1e-4));
	CHECK(pose[0].Scale.x == doctest::Approx(1.5f));

	// Weight 0 and a sample that covers nothing change no bit.
	const JointPose before = pose[0];
	ApplyLayer(pose, sample, AnimationBlendMode::Override, 0.0f, {});
	PoseSample nothing;
	nothing.Reset(1);
	ApplyLayer(pose, nothing, AnimationBlendMode::Override, 1.0f, {});
	CHECK(pose[0] == before);
	ApplyLayer(pose, sample, AnimationBlendMode::Override, 1.0f, {});
	CHECK(pose[0].Translation.x == 6.0f);
	CHECK(AngleZ(pose[0].Rotation) == doctest::Approx(80.0f).epsilon(1e-4));
}

TEST_CASE("Animation: layers of unequal weights do not depend on the sign of a quaternion")
{
	const glm::quat a = RotationZ(170.0f);
	const glm::quat b = RotationZ(-90.0f);
	const auto blend = [&](float signA, float signB) {
		std::array<JointPose, 1> pose{};
		const auto signedSample = [](const glm::quat& q, float sign) {
			return Single({}, { q.w * sign, q.x * sign, q.y * sign, q.z * sign }, glm::vec3(1.0f));
		};
		ApplyLayer(pose, signedSample(a, signA), AnimationBlendMode::Override, 1.0f, {});
		ApplyLayer(pose, signedSample(b, signB), AnimationBlendMode::Override, 0.3f, {});
		return pose[0].Rotation;
	};
	// 170 degrees towards 270 (= -90): 30 percent of 100 degrees.
	const glm::quat expected = blend(1.0f, 1.0f);
	CHECK(std::abs(AngleZ(expected) - (-160.0f)) < 0.01f);
	for (const auto& [signA, signB] : { std::pair{ -1.0f, 1.0f }, { 1.0f, -1.0f }, { -1.0f, -1.0f } })
	{
		CHECK(blend(signA, signB) == expected);
	}
}

TEST_CASE("Animation: additive layers add the difference from the reference pose")
{
	const std::array<JointPose, 1> rest{};
	const PoseSample reference = Single({ 1.0f, 0.0f, 0.0f }, RotationZ(30.0f), glm::vec3(2.0f));
	PoseSample sample = Single({ 1.0f, 4.0f, 0.0f }, RotationZ(70.0f), glm::vec3(3.0f));
	MakeAdditive(sample, reference, rest);
	std::array<JointPose, 1> pose{ JointPose{ { 0.0f, 0.0f, 5.0f }, RotationZ(100.0f), glm::vec3(4.0f) } };
	ApplyLayer(pose, sample, AnimationBlendMode::Additive, 0.5f, {});
	CHECK(pose[0].Translation.x == doctest::Approx(0.0f));
	CHECK(pose[0].Translation.y == doctest::Approx(2.0f));
	CHECK(pose[0].Translation.z == doctest::Approx(5.0f));
	CHECK(AngleZ(pose[0].Rotation) == doctest::Approx(120.0f).epsilon(1e-4)); // + half of 40
	CHECK(pose[0].Scale.x == doctest::Approx(5.0f));                          // * (1 + half of 0.5)

	// The reference itself adds nothing.
	PoseSample same = reference;
	MakeAdditive(same, reference, rest);
	const JointPose before = pose[0];
	ApplyLayer(pose, same, AnimationBlendMode::Additive, 1.0f, {});
	CHECK(pose[0].Translation == before.Translation);
	CHECK(AngleZ(pose[0].Rotation) == doctest::Approx(AngleZ(before.Rotation)));
	CHECK(pose[0].Scale == before.Scale);

	// A reference scale of zero adds no scale instead of dividing by it.
	PoseSample flat = Single({}, RotationZ(0.0f), glm::vec3(1.0f));
	MakeAdditive(flat, Single({}, RotationZ(0.0f), glm::vec3(0.0f)), rest);
	CHECK(flat.Values[0].Scale == glm::vec3(1.0f));
}

TEST_CASE("Animation: a crossfade interpolates what both sides animate and keeps what only one does")
{
	PoseSample from = Single({ 2.0f, 0.0f, 0.0f }, RotationZ(0.0f), glm::vec3(1.0f));
	PoseSample to = Single({ 6.0f, 0.0f, 0.0f }, RotationZ(90.0f), glm::vec3(1.0f));
	to.Coverage[0].Translation = 0.0f;
	from.Coverage[0].Rotation = 0.0f;
	PoseSample quarter = from;
	Crossfade(quarter, to, 0.25f);
	// Translation is only in `from`: its value, three quarters of it. Rotation only in `to`: its value, one quarter.
	CHECK(quarter.Values[0].Translation.x == 2.0f);
	CHECK(quarter.Coverage[0].Translation == doctest::Approx(0.75f));
	CHECK(AngleZ(quarter.Values[0].Rotation) == doctest::Approx(90.0f).epsilon(1e-4));
	CHECK(quarter.Coverage[0].Rotation == doctest::Approx(0.25f));
	CHECK(quarter.Coverage[0].Scale == 1.0f);

	PoseSample both = Single({ 2.0f, 0.0f, 0.0f }, RotationZ(0.0f), glm::vec3(1.0f));
	Crossfade(both, Single({ 6.0f, 0.0f, 0.0f }, RotationZ(90.0f), glm::vec3(3.0f)), 0.25f);
	CHECK(both.Values[0].Translation.x == doctest::Approx(3.0f));
	CHECK(AngleZ(both.Values[0].Rotation) == doctest::Approx(22.5f).epsilon(1e-4));
	CHECK(both.Values[0].Scale.x == doctest::Approx(1.5f));
}

TEST_CASE("Animation: bone masks weight joints by the nearest named joint above them")
{
	const Skeleton skeleton = MakeSkeleton();
	std::vector<std::string> unknown;
	const auto weights = [&](const BoneMask& mask) { return ComputeMaskWeights(skeleton, mask, unknown); };

	const auto mask = [](std::vector<std::string> include, std::vector<std::string> exclude,
	                     std::vector<BoneWeight> explicitWeights = {}) {
		return BoneMask{ std::move(include), std::move(exclude), std::move(explicitWeights) };
	};

	CHECK(weights(mask({}, {})).empty());
	CHECK(weights(mask({ "mid" }, {})) == std::vector<float>{ 0.0f, 1.0f, 1.0f, 0.0f });
	CHECK(weights(mask({}, { "mid" })) == std::vector<float>{ 1.0f, 0.0f, 0.0f, 1.0f });
	CHECK(weights(mask({ "root" }, { "mid" })) == std::vector<float>{ 1.0f, 0.0f, 0.0f, 1.0f });
	CHECK(
		weights(mask({}, {}, { { "mid", 0.25f }, { "tip", 7.0f } })) == std::vector<float>{ 1.0f, 0.25f, 1.0f, 1.0f });
	CHECK(unknown.empty());
	CHECK(weights(mask({ "tail" }, {})) == std::vector<float>(4, 0.0f));
	CHECK(unknown == std::vector<std::string>{ "tail" });
}

TEST_CASE("Animation: clips bind joints by name, preferring the tracks of the playing skeleton")
{
	const Skeleton skeleton = MakeSkeleton();
	const AssetHandle own{ 11 };
	const AssetHandle other{ 12 };
	const auto track = [](std::string joint, AssetHandle handle, float x) {
		AnimationTrack result;
		result.Joint = std::move(joint);
		result.Skeleton = handle;
		result.Translation = Curve(Interpolation::Linear, 3, { 0.0f }, { x, 0.0f, 0.0f });
		return result;
	};
	const AnimationClip clip("c", { track("mid", other, 1.0f), track("tip", own, 2.0f), track("nothing", own, 3.0f) });
	const auto sample = [&](AssetHandle handle) {
		PoseSample result;
		result.Reset(skeleton.GetJointCount());
		const std::vector<JointBinding> bindings = BindJoints(clip, skeleton, handle);
		SampleClip(clip, bindings, 0.0, result);
		return result;
	};
	const PoseSample owned = sample(own);
	CHECK(owned.Coverage[1].Translation == 0.0f);
	CHECK(owned.Coverage[2].Translation == 1.0f);
	CHECK(owned.Values[2].Translation.x == 2.0f);
	// A skeleton the clip was not made for takes every name it has.
	const PoseSample foreign = sample(AssetHandle{ 13 });
	CHECK(foreign.Coverage[1].Translation == 1.0f);
	CHECK(foreign.Coverage[2].Translation == 1.0f);
	CHECK(foreign.Coverage[2].Rotation == 0.0f);
}

TEST_CASE("Animation: model matrices compose parents before children")
{
	const Skeleton skeleton = MakeSkeleton();
	std::vector<JointPose> locals = skeleton.GetRestPose();
	locals[0] = { { 1.0f, 0.0f, 0.0f }, RotationZ(90.0f), glm::vec3(2.0f) };
	std::vector<glm::mat4> model(skeleton.GetJointCount());
	ComputeModelMatrices(skeleton, locals, model);
	// The root turns +Y into -X and doubles lengths: mid is 2 to the left of the root, tip another 2.
	CHECK(NearlyEqual(glm::vec3(model[1][3]), glm::vec3(-1.0f, 0.0f, 0.0f), 1e-5f));
	CHECK(NearlyEqual(glm::vec3(model[2][3]), glm::vec3(-3.0f, 0.0f, 0.0f), 1e-5f));
}
