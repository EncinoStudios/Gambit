#include <doctest/doctest.h>

#include "Animation/AnimationTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Animation/Tween.h"
#include "Gambit/Math/Random.h"

#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cmath>
#include <functional>
#include <map>

// Random mixes of everything an animator does: against a second implementation written from the decisions, and against
// copies of the world.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr std::array<std::string_view, 5> ClipNames = { "walk", "idle", "wave", "turn", "bow" };
	constexpr std::array<std::string_view, 6> JointNames = { "Hips", "Spine", "Head", "UpperArm.R", "Hand.L", "Chest" };

	// ---- D-123, joint by joint and channel by channel, in double precision ----

	struct PlainPose
	{
		glm::dvec3 Translation{ 0.0 };
		glm::dquat Rotation{ 1.0, 0.0, 0.0, 0.0 };
		glm::dvec3 Scale{ 1.0 };
	};

	template<typename T>
	struct PlainValue
	{
		T Value{};
		double Coverage = 0.0;
	};

	glm::dquat Shorter(const glm::dquat& from, glm::dquat to, double amount)
	{
		if (glm::dot(from, to) < 0.0)
		{
			to = -to;
		}
		return glm::normalize(glm::slerp(from, to, amount));
	}

	glm::dvec3 Shorter(const glm::dvec3& from, const glm::dvec3& to, double amount)
	{
		return from * (1.0 - amount) + to * amount;
	}

	// What a clip says about one channel of a joint, as a difference from its first frame for additive layers.
	PlainValue<glm::dvec3>
	SampleVector(const std::optional<AnimationCurve>& curve, double time, bool additive, bool scale)
	{
		if (!curve)
		{
			return {};
		}
		glm::vec3 value;
		curve->Sample(time, std::span<float>(&value.x, 3));
		if (!additive)
		{
			return { glm::dvec3(value), 1.0 };
		}
		glm::vec3 first;
		curve->Sample(0.0, std::span<float>(&first.x, 3));
		return { scale ? glm::dvec3(value) / glm::dvec3(first) : glm::dvec3(value) - glm::dvec3(first), 1.0 };
	}

	PlainValue<glm::dquat> SampleTurn(const std::optional<AnimationCurve>& curve, double time, bool additive)
	{
		if (!curve)
		{
			return {};
		}
		const glm::dquat value(curve->SampleRotation(time));
		return { additive ? glm::inverse(glm::dquat(curve->SampleRotation(0.0))) * value : value, 1.0 };
	}

	// A crossfade mixes how much each side says, and what they say in proportion to that.
	template<typename T>
	PlainValue<T> Fade(const PlainValue<T>& from, const PlainValue<T>& to, double fraction)
	{
		const double coverage = from.Coverage * (1.0 - fraction) + to.Coverage * fraction;
		if (coverage <= 0.0)
		{
			return {};
		}
		return { from.Coverage <= 0.0     ? to.Value
			         : to.Coverage <= 0.0 ? from.Value
			                              : Shorter(from.Value, to.Value, to.Coverage * fraction / coverage),
			     coverage };
	}

	// The weight a mask gives a joint: that of the nearest named joint at or above it.
	double MaskWeight(const Skeleton& rig, const BoneMask& mask, size_t joint)
	{
		for (auto index = static_cast<int32_t>(joint); index >= 0;
		     index = rig.GetJoints()[static_cast<size_t>(index)].Parent)
		{
			const std::string& name = rig.GetJoints()[static_cast<size_t>(index)].Name;
			if (std::ranges::find(mask.Exclude, name) != mask.Exclude.end())
			{
				return 0.0;
			}
			if (const auto entry = std::ranges::find(mask.Weights, name, &BoneWeight::Joint);
			    entry != mask.Weights.end())
			{
				return static_cast<double>(entry->Weight);
			}
			if (std::ranges::find(mask.Include, name) != mask.Include.end())
			{
				return 1.0;
			}
		}
		return mask.Include.empty() ? 1.0 : 0.0;
	}

	const AnimationTrack* TrackOf(const AnimationClip* clip, std::string_view joint)
	{
		if (clip == nullptr)
		{
			return nullptr;
		}
		const auto found = std::ranges::find(clip->GetTracks(), joint, &AnimationTrack::Joint);
		return found != clip->GetTracks().end() ? &*found : nullptr;
	}

	std::vector<PlainPose> PosePlainly(
		const Skeleton& rig, const AnimatorComponent& animator, const std::function<const AnimationClip*(UUID)>& find)
	{
		std::vector<PlainPose> pose;
		for (size_t joint = 0; joint < rig.GetJointCount(); ++joint)
		{
			const SkeletonJoint& source = rig.GetJoints()[joint];
			PlainPose& out = pose.emplace_back();
			out.Translation = source.Rest.Translation;
			out.Rotation = glm::dquat(source.Rest.Rotation);
			out.Scale = source.Rest.Scale;
			for (const AnimationLayer& layer : animator.Layers)
			{
				const bool additive = layer.BlendMode == AnimationBlendMode::Additive;
				const auto read = [&](UUID clip, double time, auto& translation, auto& rotation, auto& scale) {
					if (const AnimationTrack* track = TrackOf(find(clip), source.Name))
					{
						translation = SampleVector(track->Translation, time, additive, false);
						rotation = SampleTurn(track->Rotation, time, additive);
						scale = SampleVector(track->Scale, time, additive, true);
					}
				};
				PlainValue<glm::dvec3> translation;
				PlainValue<glm::dquat> rotation;
				PlainValue<glm::dvec3> scale;
				read(layer.Clip, layer.Time, translation, rotation, scale);
				if (layer.Fade.Duration > 0.0f)
				{
					PlainValue<glm::dvec3> nextTranslation;
					PlainValue<glm::dquat> nextRotation;
					PlainValue<glm::dvec3> nextScale;
					read(layer.Fade.TargetClip, layer.Fade.Time, nextTranslation, nextRotation, nextScale);
					const double fraction = static_cast<double>(layer.Fade.Elapsed / layer.Fade.Duration);
					translation = Fade(translation, nextTranslation, fraction);
					rotation = Fade(rotation, nextRotation, fraction);
					scale = Fade(scale, nextScale, fraction);
				}
				const double amount = static_cast<double>(layer.Weight) * MaskWeight(rig, layer.Mask, joint);
				if (translation.Coverage > 0.0)
				{
					const double weight = amount * translation.Coverage;
					out.Translation = additive ? out.Translation + weight * translation.Value
											   : Shorter(out.Translation, translation.Value, weight);
				}
				if (rotation.Coverage > 0.0)
				{
					const double weight = amount * rotation.Coverage;
					out.Rotation = additive
						? out.Rotation * Shorter(glm::dquat(1.0, 0.0, 0.0, 0.0), rotation.Value, weight)
						: Shorter(out.Rotation, rotation.Value, weight);
				}
				if (scale.Coverage > 0.0)
				{
					const double weight = amount * scale.Coverage;
					out.Scale = additive ? out.Scale * Shorter(glm::dvec3(1.0), scale.Value, weight)
										 : Shorter(out.Scale, scale.Value, weight);
				}
			}
		}
		return pose;
	}

	// ---- Random gameplay ----

	// One thing that gameplay does to an animator, the same for every world it is done to.
	using Deed = std::function<void(World&, Entity)>;

	Deed MakeDeed(Random& random, AnimationScene& scene)
	{
		const auto pick = [&](const auto& list) {
			return std::string(list[random.NextBounded(static_cast<uint32_t>(list.size()))]);
		};
		const UUID clip = scene.Clip(pick(ClipNames));
		const auto layer = static_cast<size_t>(random.RangeInt(0, 2));
		const float number = random.NextFloat01();
		const std::string joint = pick(JointNames);
		const glm::vec3 vector = random.InsideUnitSphere();
		switch (random.RangeInt(0, 9))
		{
			case 0:
			case 1:
				return [=](World& world, Entity entity) {
					const PlayOptions options{ .Layer = std::format("L{}", layer),
						                       .Fade = number < 0.3f ? 0.0f : number,
						                       .Loop = vector.x > -0.2f,
						                       .Speed = vector.y * 2.0f };
					REQUIRE(PlayClip(world, entity, clip, options).HasValue());
				};
			case 2:
				return [=](World& world, Entity entity) {
					const size_t count = entity.GetComponent<AnimatorComponent>().Layers.size();
					REQUIRE(StopLayer(world, entity, layer % count, number < 0.3f ? 0.0f : number).HasValue());
				};
			case 3:
				return [=](World&, Entity entity) {
					std::vector<AnimationLayer>& layers = entity.GetComponent<AnimatorComponent>().Layers;
					AnimationLayer& changed = layers[layer % layers.size()];
					changed.Weight = number < 0.2f ? 0.0f : number;
					changed.BlendMode = vector.x > 0.0f ? AnimationBlendMode::Additive : AnimationBlendMode::Override;
				};
			case 4:
				return [=](World&, Entity entity) {
					std::vector<AnimationLayer>& layers = entity.GetComponent<AnimatorComponent>().Layers;
					layers[layer % layers.size()].Mask = vector.x > 0.0f
						? BoneMask{ { joint }, {}, {} }
						: BoneMask{ {}, { joint }, { { "Spine", number } } };
				};
			case 5:
				return [=](World& world, Entity entity) {
					const Result<uint32_t> index = FindJoint(world, entity, joint);
					REQUIRE(index.HasValue());
					JointOverride change;
					change.Joint = *index;
					change.Rotation = glm::normalize(glm::quat(1.0f, vector.x, vector.y, vector.z));
					change.ModelSpace = number < 0.5f;
					REQUIRE(OverrideJoint(world, entity, change).HasValue());
				};
			case 6:
				return [=](World&, Entity entity) {
					TweenTrack track;
					track.Field = vector.x > 0.0f ? "Transform.Scale" : "Animator.Layers.1.Weight";
					track.To =
						vector.x > 0.0f ? std::vector<double>{ 1.0, 1.0 + number, 1.0 } : std::vector<double>{ number };
					track.Duration = number;
					static_cast<void>(AddTween(entity, track));
				};
			case 7:
				return [=](World&, Entity entity) {
					entity.GetComponent<AnimatorComponent>().RootMotion = number < 0.4f
						? RootMotionMode::ApplyToTransform
						: number < 0.7f ? RootMotionMode::Extract
										: RootMotionMode::Ignore;
				};
			case 8:
				return [=](World&, Entity entity) {
					std::vector<AnimationLayer>& layers = entity.GetComponent<AnimatorComponent>().Layers;
					AnimationLayer& changed = layers[layer % layers.size()];
					changed.Playing = number > 0.3f;
					changed.Time = static_cast<double>(number);
				};
			default:
				return [=](World& world, Entity entity) { world.SetEnabled(entity, number > 0.3f); };
		}
	}
}

TEST_CASE("Animation: layers, masks and crossfades blend as the plain definition says")
{
	AnimationScene scene;
	const Ref<Skeleton> rig = scene.Project.Assets.GetAsset<Skeleton>(scene.Component().Skeleton);
	REQUIRE(rig != nullptr);
	const auto find = [&](UUID clip) {
		return clip.IsValid() ? scene.Project.Assets.GetAsset<AnimationClip>(clip).get() : nullptr;
	};
	Random random(123);
	const auto name = [&] {
		return std::string(JointNames[random.NextBounded(static_cast<uint32_t>(JointNames.size()))]);
	};
	const auto clip = [&] {
		return random.NextBool(0.1f)
			? UUID()
			: scene.Clip(ClipNames[random.NextBounded(static_cast<uint32_t>(ClipNames.size()))]);
	};
	double worst = 0.0;
	for (int round = 0; round < 300; ++round)
	{
		std::vector<AnimationLayer>& layers = scene.Component().Layers;
		layers.clear(); // else a crossfade of the last round goes on from where it was
		scene.Step(1, 1.0f / 60.0f);
		layers.assign(static_cast<size_t>(random.RangeInt(1, 4)), AnimationLayer());
		for (AnimationLayer& layer : layers)
		{
			layer.Clip = clip();
			layer.Time = random.NextDouble01();
			layer.Weight = random.NextBool(0.3f) ? 1.0f : random.NextFloat01();
			layer.BlendMode = random.NextBool(0.4f) ? AnimationBlendMode::Additive : AnimationBlendMode::Override;
			for (int entry = random.RangeInt(0, 2); entry > 0; --entry)
			{
				layer.Mask.Include.push_back(name());
			}
			for (int entry = random.RangeInt(0, 1); entry > 0; --entry)
			{
				layer.Mask.Exclude.push_back(name());
				layer.Mask.Weights.push_back({ name(), random.NextFloat01() });
			}
			if (random.NextBool())
			{
				layer.Fade.TargetClip = clip();
				layer.Fade.Duration = 1.0f;
				layer.Fade.Elapsed = 0.8f * random.NextFloat01();
				layer.Fade.Time = random.NextDouble01();
			}
		}
		scene.Step(1, 1.0f / 60.0f);
		const std::vector<PlainPose> expected = PosePlainly(*rig, scene.Component(), find);
		const std::vector<JointPose> pose =
			ReadPose(scene.Animator.GetComponent<PoseComponent>(), rig->GetJointCount());
		REQUIRE(pose.size() == expected.size());
		for (size_t joint = 0; joint < pose.size(); ++joint)
		{
			const glm::dvec3 translation = glm::abs(glm::dvec3(pose[joint].Translation) - expected[joint].Translation);
			const glm::dvec3 scale = glm::abs(glm::dvec3(pose[joint].Scale) - expected[joint].Scale);
			const double rotation =
				1.0 - std::abs(glm::dot(glm::dquat(pose[joint].Rotation), expected[joint].Rotation));
			worst =
				std::max({ worst, translation.x, translation.y, translation.z, scale.x, scale.y, scale.z, rotation });
		}
		INFO("round ", round);
		REQUIRE(worst < 1e-4);
	}
}

TEST_CASE("Animation: copies of a world go on alike in the middle of anything")
{
	for (uint64_t seed = 1; seed <= 12; ++seed)
	{
		CAPTURE(seed);
		Random random(seed);
		AnimationScene scene;
		scene.Play("walk");
		Scope<World> copy;
		for (int tick = 0; tick < 240; ++tick)
		{
			CAPTURE(tick);
			if (tick % 40 == 20)
			{
				copy = World::Copy(*scene.Scene);
				scene.Start(*copy);
			}
			if (random.NextBool(0.3f))
			{
				const Deed deed = MakeDeed(random, scene);
				deed(*scene.Scene, scene.Animator);
				if (copy != nullptr)
				{
					deed(*copy, copy->TryGetEntity(scene.Animator.GetUUID()));
				}
			}
			scene.Step(1, 1.0f / 60.0f);
			if (copy != nullptr)
			{
				copy->Tick(TimeStep(1.0f / 60.0f));
				REQUIRE(copy->ComputeStateHash() == scene.Scene->ComputeStateHash());
			}
		}
	}
}
