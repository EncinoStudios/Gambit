#include <doctest/doctest.h>

#include "Animation/AnimationTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Animation/AnimationWorld.h"

#include <algorithm>
#include <cmath>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	const glm::vec3 AxisX{ 1.0f, 0.0f, 0.0f };
	const glm::vec3 AxisY{ 0.0f, 1.0f, 0.0f };
	const glm::vec3 AxisZ{ 0.0f, 0.0f, 1.0f };

	// Runs a function in a phase of every tick.
	class Probe final : public ISystem
	{
	public:
		Probe(SystemPhase phase, std::function<void(World&)> action)
			: m_Phase(phase), m_Action(std::move(action))
		{}

		[[nodiscard]] std::string_view GetName() const override { return "Probe"; }
		[[nodiscard]] SystemPhase GetPhase() const override { return m_Phase; }
		void OnUpdate(World& world, TimeStep) override { m_Action(world); }

	private:
		SystemPhase m_Phase;
		std::function<void(World&)> m_Action;
	};
}

TEST_CASE("Animation: an animator has the rest pose from the start and the clip's pose at its time")
{
	AnimationScene scene;
	REQUIRE(scene.Animator.HasComponent<PoseComponent>());
	CHECK(scene.Animator.GetComponent<PoseComponent>().Translations.size() == 21);
	CHECK(NearlyEqual(scene.Local("Hips").Translation, glm::vec3(0.0f, 1.0f, 0.0f)));

	scene.Play("walk");
	scene.Step(1);
	CHECK(scene.Layer().Time == 0.25);
	// walk at a quarter: the hips are 0.3 m along, the left leg 30 degrees forward.
	CHECK(NearlyEqual(scene.Local("Hips").Translation, glm::vec3(0.0f, 1.0f, 0.3f), 1e-5f));
	CHECK(SameRotation(scene.Local("UpperLeg.L").Rotation, Turned(AxisX, -30.0f)));
	CHECK(SameRotation(scene.Local("UpperLeg.R").Rotation, Turned(AxisX, 30.0f)));
	// Joints the clip does not move stay in the rest pose.
	CHECK(NearlyEqual(scene.Local("Spine").Translation, glm::vec3(0.0f, 0.15f, 0.0f), 1e-5f));

	scene.Step(3);
	CHECK(scene.Layer().Time == 0.0);
	scene.Layer().Speed = 2.0f;
	scene.Step(1);
	CHECK(scene.Layer().Time == 0.5);
	scene.Layer().Playing = false;
	scene.Step(1);
	CHECK(scene.Layer().Time == 0.5);
	// Edited from outside: every field counts at the next tick.
	scene.Layer().Time = 0.25;
	scene.Step(1);
	CHECK(NearlyEqual(scene.Local("Hips").Translation, glm::vec3(0.0f, 1.0f, 0.3f), 1e-5f));
	scene.Layer().Weight = 0.5f;
	scene.Step(1);
	CHECK(NearlyEqual(scene.Local("Hips").Translation, glm::vec3(0.0f, 1.0f, 0.15f), 1e-5f));
	CHECK(SameRotation(scene.Local("UpperLeg.L").Rotation, Turned(AxisX, -15.0f)));
}

TEST_CASE("Animation: events of the rig fire exactly once per loop and carry their layer and weight")
{
	AnimationScene scene;
	scene.Play("walk");
	int left = 0;
	int right = 0;
	for (int tick = 0; tick < 300; ++tick)
	{
		scene.Step(1, 1.0f / 60.0f);
		for (const AnimationEvent& event : scene.Scene->Events<AnimationEvent>().ViewCurrent())
		{
			CHECK(event.Entity == scene.Animator.GetUUID());
			CHECK(event.Layer == "Base");
			CHECK(event.Clip == scene.Clip("walk"));
			CHECK(event.Weight == 1.0f);
			left += event.Name == "FootstepL" ? 1 : 0;
			right += event.Name == "FootstepR" ? 1 : 0;
		}
	}
	CHECK(left == 5);
	CHECK(right == 5);
	// A layer of weight 0 advances and fires nothing.
	scene.Layer().Weight = 0.0f;
	const double before = scene.Layer().Time;
	for (int tick = 0; tick < 90; ++tick)
	{
		scene.Step(1, 1.0f / 60.0f);
		CHECK(scene.TickEvents().empty());
	}
	CHECK(scene.Layer().Time != doctest::Approx(before));
}

TEST_CASE("Animation: both clips of a crossfade fire their events, weighted by how much they show")
{
	GltfBuilder gltf = ConstantClips();
	gltf.Document["animations"][0]["extras"] =
		Json::parse(R"({ "Events": [ { "Time": 0.3, "Name": "Early" }, { "Time": 0.9, "Name": "Last" } ] })");
	gltf.Document["animations"][1]["extras"] =
		Json::parse(R"({ "Events": [ { "Time": 0.0, "Name": "Begin" }, { "Time": 0.6, "Name": "Late" } ] })");
	AnimationScene scene(gltf);
	scene.Play("one");
	scene.Step(1, 0.0f);
	scene.Play("two", { .Layer = {}, .Fade = 1.0f, .Loop = {}, .Speed = {} });
	std::vector<std::pair<std::string, float>> events;
	for (int tick = 0; tick < 4; ++tick)
	{
		scene.Step(1);
		for (const AnimationEvent& event : scene.Scene->Events<AnimationEvent>().ViewCurrent())
		{
			events.emplace_back(event.Name, event.Weight);
		}
	}
	// The shares of the two in the middle of the tick, so that no event of a clip that shows is lost.
	const std::vector<std::pair<std::string, float>> expected = {
		{ "Begin", 0.125f }, { "Early", 0.625f }, { "Late", 0.625f }, { "Last", 0.125f }, { "Begin", 0.875f }
	};
	CHECK(events == expected);
}

TEST_CASE("Animation: a clip that an interrupted crossfade froze fires no more events")
{
	AnimationScene scene;
	const PlayOptions fade{ .Layer = {}, .Fade = 1.0f, .Loop = {}, .Speed = {} };
	scene.Play("walk"); // steps at 0.25 and 0.75
	scene.Step(1, 0.1f);
	scene.Play("idle", fade);
	scene.Step(1, 0.05f);
	REQUIRE(scene.TickEvents().empty());
	scene.Play("turn", fade);
	for (int tick = 0; tick < 19; ++tick)
	{
		scene.Step(1, 0.05f);
		const std::vector<std::string> events = scene.TickEvents();
		CHECK(std::ranges::none_of(events, [](const std::string& name) { return name.starts_with("Footstep"); }));
	}
}

TEST_CASE("Animation: a crossfade moves from one clip to the other over its duration")
{
	AnimationScene scene(ConstantClips());
	scene.Play("one");
	scene.Step(1);
	CHECK(scene.Local("A").Translation.x == 1.0f);

	scene.Play("two", { .Layer = {}, .Fade = 1.0f, .Loop = {}, .Speed = {} });
	for (const float expected : { 1.5f, 2.0f, 2.5f })
	{
		scene.Step(1);
		CAPTURE(expected);
		CHECK(scene.Local("A").Translation.x == doctest::Approx(expected));
		CHECK(scene.Layer().Clip == scene.Clip("one"));
	}
	scene.Step(1);
	CHECK(scene.Local("A").Translation.x == 3.0f);
	CHECK(scene.Layer().Clip == scene.Clip("two"));
	CHECK(scene.Layer().Fade.Duration == 0.0f);
	// Asking again for what plays changes nothing.
	scene.Play("two", { .Layer = {}, .Fade = 1.0f, .Loop = {}, .Speed = {} });
	CHECK(scene.Layer().Fade.Duration == 0.0f);
}

TEST_CASE("Animation: a crossfade during a crossfade starts from the visible pose without a jump")
{
	AnimationScene scene(ConstantClips());
	scene.Play("one");
	scene.Step(1);
	const PlayOptions fade{ .Layer = {}, .Fade = 1.0f, .Loop = {}, .Speed = {} };
	scene.Play("two", fade);
	scene.Step(2); // halfway: x = 2
	scene.Play("ten", fade);
	for (const float expected : { 4.0f, 6.0f, 8.0f, 10.0f })
	{
		scene.Step(1);
		CAPTURE(expected);
		CHECK(scene.Local("A").Translation.x == doctest::Approx(expected));
	}
	CHECK(scene.Layer().Clip == scene.Clip("ten"));

	// Interrupted twice, and fading out: towards the rest pose.
	scene.Play("one", fade);
	scene.Step(2); // 5.5
	scene.Play("two", fade);
	scene.Step(2); // halfway from 5.5 to 3
	CHECK(scene.Local("A").Translation.x == doctest::Approx(4.25f));
	REQUIRE(StopLayer(*scene.Scene, scene.Animator, 0, 1.0f).HasValue());
	scene.Step(2);
	CHECK(scene.Local("A").Translation.x == doctest::Approx(2.125f));
	scene.Step(2);
	CHECK(scene.Local("A").Translation.x == 0.0f);
	CHECK_FALSE(scene.Layer().Clip.IsValid());
}

TEST_CASE("Animation: a crossfade set back to its start goes on from the visible pose")
{
	AnimationScene scene(ConstantClips());
	scene.Play("one");
	scene.Step(1);
	scene.Play("two", { .Layer = {}, .Fade = 1.0f, .Loop = {}, .Speed = {} });
	scene.Step(2);
	REQUIRE(scene.Local("A").Translation.x == doctest::Approx(2.0f));
	scene.Layer().Fade.Elapsed = 0.0f;
	for (const float expected : { 2.25f, 2.5f, 2.75f, 3.0f })
	{
		scene.Step(1);
		CAPTURE(expected);
		CHECK(scene.Local("A").Translation.x == doctest::Approx(expected));
	}
	CHECK(scene.Layer().Clip == scene.Clip("two"));
}

TEST_CASE("Animation: layers override and add in order, under their masks")
{
	AnimationScene scene(ConstantClips());
	scene.Play("two");
	scene.Play("both", { .Layer = "Top", .Fade = 0.0f, .Loop = {}, .Speed = {} });
	scene.Layer(1).Weight = 0.5f;
	scene.Step(1);
	CHECK(scene.Local("A").Translation.x == doctest::Approx(4.0f)); // halfway from 3 to 5
	CHECK(SameRotation(scene.Local("B").Rotation, Turned(AxisZ, 45.0f)));

	scene.Layer(1).Mask.Include = { "B" };
	scene.Step(1);
	CHECK(scene.Local("A").Translation.x == 3.0f);
	CHECK(SameRotation(scene.Local("B").Rotation, Turned(AxisZ, 45.0f)));
	scene.Layer(1).Mask = {};
	scene.Layer(1).Mask.Exclude = { "B" };
	scene.Step(1);
	CHECK(scene.Local("A").Translation.x == doctest::Approx(4.0f));
	CHECK(SameRotation(scene.Local("B").Rotation, Turned(AxisZ, 0.0f)));

	// Additive: a clip that does not change from its first frame adds nothing.
	scene.Layer(1).BlendMode = AnimationBlendMode::Additive;
	scene.Step(1);
	CHECK(scene.Local("A").Translation.x == 3.0f);
}

TEST_CASE("Animation: an additive layer of the rig bends the spine on top of the walk")
{
	AnimationScene scene;
	scene.Play("walk");
	scene.Play("bow", { .Layer = "Bow", .Fade = 0.0f, .Loop = false, .Speed = {} });
	scene.Layer(1).BlendMode = AnimationBlendMode::Additive;
	scene.Step(2); // bow at 0.5: 20 degrees
	CHECK(SameRotation(scene.Local("Spine").Rotation, Turned(AxisX, 20.0f)));
	CHECK(NearlyEqual(scene.Local("Hips").Translation, glm::vec3(0.0f, 1.0f, 0.6f), 1e-5f));
	scene.Layer(1).Weight = 0.5f;
	scene.Step(1); // bow at 0.75: 10 degrees, half of it
	CHECK(SameRotation(scene.Local("Spine").Rotation, Turned(AxisX, 5.0f)));
}

TEST_CASE("Animation: joint overrides count for one tick, whenever they are made")
{
	AnimationScene scene(ConstantClips());
	scene.Play("two");
	scene.Step(1);
	const auto override = [&](float x) {
		JointOverride change;
		change.Joint = scene.Joint("A");
		change.Translation = glm::vec3(x, 0.0f, 0.0f);
		REQUIRE(OverrideJoint(*scene.Scene, scene.Animator, change).HasValue());
	};
	// Between ticks: it waits for the next sampled pose.
	override(7.0f);
	CHECK(scene.Local("A").Translation.x == 3.0f);
	scene.Step(1);
	CHECK(scene.Local("A").Translation.x == 7.0f);
	scene.Step(1);
	CHECK(scene.Local("A").Translation.x == 3.0f);

	// Before the Animation phase of a tick it waits for that tick's pose; after it, it changes the pose at once.
	float wanted = 8.0f;
	float seen = 0.0f;
	SystemPhase phase = SystemPhase::Update;
	const auto run = [&] {
		REQUIRE(scene.Scene->GetScheduler()
		            .AddSystem(CreateScope<Probe>(
						phase,
						[&](World&) {
							override(wanted);
							seen = scene.Local("A").Translation.x;
						}))
		            .HasValue());
		scene.Step(1);
		REQUIRE(scene.Scene->GetScheduler().RemoveSystem("Probe"));
	};
	run();
	CHECK(seen == 3.0f);
	CHECK(scene.Local("A").Translation.x == 8.0f);
	phase = SystemPhase::LateUpdate;
	wanted = 9.0f;
	run();
	CHECK(seen == 9.0f);
	CHECK(scene.Local("A").Translation.x == 9.0f);
	scene.Step(1);
	CHECK(scene.Local("A").Translation.x == 3.0f);

	// In model space: B one above A, asked to be at a place of the animator's space.
	JointOverride change;
	change.Joint = scene.Joint("B");
	change.ModelSpace = true;
	change.Translation = glm::vec3(5.0f, 5.0f, 0.0f);
	REQUIRE(OverrideJoint(*scene.Scene, scene.Animator, change).HasValue());
	scene.Step(1);
	const Result<glm::mat4> model = GetJointModel(*scene.Scene, scene.Animator, scene.Joint("B"));
	REQUIRE(model.HasValue());
	CHECK(NearlyEqual(glm::vec3((*model)[3]), glm::vec3(5.0f, 5.0f, 0.0f), 1e-5f));
	CHECK(NearlyEqual(scene.Local("B").Translation, glm::vec3(2.0f, 5.0f, 0.0f), 1e-5f));

	change.Translation = glm::vec3(std::numeric_limits<float>::quiet_NaN());
	CHECK_FALSE(OverrideJoint(*scene.Scene, scene.Animator, change).HasValue());
	change.Joint = 99;
	change.Translation.reset();
	CHECK_FALSE(OverrideJoint(*scene.Scene, scene.Animator, change).HasValue());
}

TEST_CASE("Animation: root motion is kept, extracted, or moves the entity")
{
	AnimationScene scene;
	scene.Play("walk");
	scene.Component().RootMotion = RootMotionMode::Extract;
	for (int tick = 0; tick < 6; ++tick)
	{
		scene.Step(1);
		const PoseComponent& pose = scene.Animator.GetComponent<PoseComponent>();
		CAPTURE(tick);
		// 0.3 m every quarter second, also over the wrap; the hips stay above where they rest.
		CHECK(NearlyEqual(pose.RootMotionTranslation, glm::vec3(0.0f, 0.0f, 0.3f), 1e-5f));
		CHECK(scene.Local("Hips").Translation.z == doctest::Approx(0.0f));
		CHECK(scene.Local("Hips").Translation.x == doctest::Approx(0.0f));
	}
	CHECK(scene.Animator.GetComponent<TransformComponent>().Translation == glm::vec3(0.0f));

	scene.Component().RootMotion = RootMotionMode::ApplyToTransform;
	TransformComponent& transform = scene.Animator.GetComponent<TransformComponent>();
	transform.Rotation = Turned(AxisY, 90.0f); // forward is +X
	transform.Scale = glm::vec3(2.0f);
	scene.Step(8); // two seconds: 2.4 m, scaled by 2
	CHECK(NearlyEqual(transform.Translation, glm::vec3(4.8f, 0.0f, 0.0f), 1e-4f));
	// One step over several loops moves as far as the loops do.
	scene.Step(1, 3.5f);
	CHECK(NearlyEqual(transform.Translation, glm::vec3(4.8f + 8.4f, 0.0f, 0.0f), 1e-4f));
}

TEST_CASE("Animation: root motion turns the entity, and the pose keeps what is left")
{
	AnimationScene scene;
	scene.Component().RootMotion = RootMotionMode::ApplyToTransform;
	scene.Play("turn", { .Layer = {}, .Fade = 0.0f, .Loop = false, .Speed = {} });
	scene.Step(4);
	const TransformComponent& transform = scene.Animator.GetComponent<TransformComponent>();
	CHECK(SameRotation(transform.Rotation, Turned(AxisY, 90.0f)));
	CHECK(NearlyEqual(transform.Translation, glm::vec3(0.0f, 0.0f, 1.0f), 1e-4f));
	CHECK(SameRotation(scene.Local("Hips").Rotation, Turned(AxisY, 0.0f)));
	CHECK(NearlyEqual(scene.Local("Hips").Translation, glm::vec3(0.0f, 1.0f, 0.0f), 1e-5f));
	scene.Step(1);
	CHECK(SameRotation(transform.Rotation, Turned(AxisY, 90.0f)));

	// A root motion joint that is not there is reported.
	scene.Component().RootMotionJoint = "Pelvis";
	const ScopedLogCapture log;
	scene.Step(1);
	CHECK(log.Contains(LogLevel::Warn, "no root motion joint 'Pelvis'"));
}

TEST_CASE("Animation: clips move the entities of nodes no skin uses")
{
	AnimationScene scene;
	const Entity spinner = scene.Scene->FindEntityByName("Spinner");
	REQUIRE(spinner);
	scene.Play("idle");
	scene.Step(2); // 0.5 s: a quarter turn
	const TransformComponent& transform = spinner.GetComponent<TransformComponent>();
	CHECK(SameRotation(transform.Rotation, Turned(AxisY, 90.0f)));
	CHECK(NearlyEqual(transform.Translation, glm::vec3(0.0f, 2.1f, 0.0f)));
	CHECK(NearlyEqual(transform.Scale, glm::vec3(0.2f, 0.05f, 0.05f)));
	// Half weight: halfway between where it was and where the clip has it.
	scene.Layer().Weight = 0.5f;
	scene.Step(2); // 1 s: the clip says half a turn
	CHECK(SameRotation(transform.Rotation, Turned(AxisY, 90.0f)));
}

TEST_CASE("Animation: attached entities follow their joint in the same tick")
{
	AnimationScene scene;
	const Entity hand = scene.Scene->FindEntityByName("Hand.R");
	const Entity torch = scene.Scene->FindEntityByName("Torch");
	const auto torchAt = [&] { return glm::vec3(torch.GetComponent<WorldTransformComponent>().Matrix[3]); };
	scene.Step(1);
	CHECK(NearlyEqual(torchAt(), glm::vec3(-0.84f, 1.45f, 0.0f), 1e-5f));

	scene.Animator.GetComponent<TransformComponent>().Translation = glm::vec3(10.0f, 0.0f, 0.0f);
	scene.Play("walk");
	scene.Step(1);
	const Result<glm::mat4> joint = GetJointModel(*scene.Scene, scene.Animator, scene.Joint("Hand.R"));
	REQUIRE(joint.HasValue());
	const glm::mat4 expected = scene.Scene->ComputeWorldTransform(scene.Animator) * *joint;
	CHECK(NearlyEqual(hand.GetComponent<WorldTransformComponent>().Matrix, expected, 1e-4f));

	// Somewhere else in the hierarchy, and with an offset: the same place in the world.
	REQUIRE(scene.Scene->SetParent(hand, Entity()).HasValue());
	BoneAttachmentComponent& attachment =
		scene.Scene->FindEntityByName("Hand.R").GetComponent<BoneAttachmentComponent>();
	attachment.Translation = glm::vec3(0.0f, 0.5f, 0.0f);
	scene.Step(1);
	const glm::mat4 moved = scene.Scene->ComputeWorldTransform(scene.Animator)
		* *GetJointModel(*scene.Scene, scene.Animator, scene.Joint("Hand.R"));
	CHECK(NearlyEqual(
		glm::vec3(hand.GetComponent<WorldTransformComponent>().Matrix[3]),
		glm::vec3(moved * glm::vec4(0.0f, 0.5f, 0.0f, 1.0f)), 1e-4f));

	const ScopedLogCapture log;
	attachment.Joint = "Tail";
	scene.Step(2);
	CHECK(
		std::ranges::count_if(
			log.GetEntries(),
			[](const LogEntry& entry) { return entry.Message.find("finds no joint 'Tail'") != std::string::npos; })
		== 1);
	CHECK(scene.Scene->GetProblems().size() == 1);
}

TEST_CASE("Animation: what an animator cannot play is reported once")
{
	AnimationScene scene;
	scene.Layer().Clip = UUID{ 12345 };
	scene.Play("walk", { .Layer = "Masked", .Fade = 0.0f, .Loop = {}, .Speed = {} });
	scene.Layer(1).Mask.Include = { "Wing" };
	scene.Step(3);
	const std::vector<std::string> problems = scene.Scene->GetProblems();
	REQUIRE(problems.size() == 2);
	CHECK(problems[0].find("cannot be loaded") != std::string::npos);
	CHECK(problems[1].find("names no joint 'Wing'") != std::string::npos);
	CHECK_FALSE(FindClip(*scene.Scene, scene.Animator, "run").HasValue());
	CHECK(FindClip(*scene.Scene, scene.Animator, "walk").HasValue());
	CHECK_FALSE(FindJoint(*scene.Scene, scene.Animator, "Wing").HasValue());
}

TEST_CASE("Animation: edit mode previews the pose without changing the scene")
{
	AnimationScene scene;
	scene.Layer().Clip = scene.Clip("idle");
	scene.Layer().Time = 0.5;
	const uint64_t before = scene.Scene->ComputeStateHash();
	scene.Step(3, 0.25f, SimulationMode::Edit);
	CHECK(scene.Layer().Time == 0.5);
	CHECK(SameRotation(
		scene.Scene->FindEntityByName("Spinner").GetComponent<TransformComponent>().Rotation, Turned(AxisY, 0.0f)));
	CHECK(SameRotation(scene.Local("Chest").Rotation, Turned(AxisX, 3.0f), 1e-2f));
	CHECK(scene.Scene->Events<AnimationEvent>().ViewCurrent().empty());
	CHECK(scene.Scene->ComputeStateHash() != before); // the pose is state
}

TEST_CASE("Animation: copies continue identically through crossfades and overrides, and runs hash equal")
{
	const auto run = [](AnimationScene& scene) {
		scene.Component().RootMotion = RootMotionMode::ApplyToTransform;
		scene.Play("walk");
		scene.Play("wave", { .Layer = "Arm", .Fade = 0.0f, .Loop = {}, .Speed = {} });
		scene.Step(20, 1.0f / 60.0f);
		scene.Play("idle", { .Layer = {}, .Fade = 0.5f, .Loop = {}, .Speed = {} });
		scene.Step(10, 1.0f / 60.0f);
		scene.Play("turn", { .Layer = {}, .Fade = 0.5f, .Loop = {}, .Speed = {} });
		scene.Step(5, 1.0f / 60.0f);
		JointOverride change;
		change.Joint = scene.Joint("Head");
		change.Rotation = Turned(AxisY, 30.0f);
		REQUIRE(OverrideJoint(*scene.Scene, scene.Animator, change).HasValue());
	};
	AnimationScene first;
	AnimationScene second;
	run(first);
	run(second);

	const Scope<World> copy = World::Copy(*first.Scene);
	first.Start(*copy);
	CHECK(copy->ComputeStateHash() == first.Scene->ComputeStateHash());
	for (int tick = 0; tick < 60; ++tick)
	{
		first.Step(1, 1.0f / 60.0f);
		second.Step(1, 1.0f / 60.0f);
		copy->Tick(TimeStep(1.0f / 60.0f));
		CAPTURE(tick);
		REQUIRE(copy->ComputeStateHash() == first.Scene->ComputeStateHash());
	}
	// Two scenes made alike differ only in their UUIDs, which the hash covers: compare their poses.
	CHECK(
		first.Animator.GetComponent<PoseComponent>().Rotations
		== second.Animator.GetComponent<PoseComponent>().Rotations);
	CHECK(
		first.Animator.GetComponent<TransformComponent>().Translation
		== second.Animator.GetComponent<TransformComponent>().Translation);
}

TEST_CASE("Animation: a disabled animator stands still and goes on where it was")
{
	AnimationScene scene;
	scene.Play("walk");
	scene.Step(1);
	scene.Scene->SetEnabled(scene.Animator, false);
	scene.Step(4);
	CHECK(scene.Layer().Time == 0.25);
	CHECK(scene.TickEvents().empty());
	scene.Scene->SetEnabled(scene.Animator, true);
	scene.Step(1);
	CHECK(scene.Layer().Time == 0.5);
	CHECK(scene.TickEvents() == std::vector<std::string>{});
}
