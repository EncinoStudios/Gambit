#include <doctest/doctest.h>

#include "Animation/AnimationTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Math/Random.h"
#include "Gambit/Serialization/EntityData.h"

#include <algorithm>
#include <cmath>
#include <limits>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// The transform of a joint in the world as of the last Animation phase.
	glm::mat4 JointWorld(World& world, Entity animator, std::string_view joint)
	{
		const Result<uint32_t> index = FindJoint(world, animator, joint);
		REQUIRE(index.HasValue());
		const Result<glm::mat4> model = GetJointModel(world, animator, *index);
		REQUIRE(model.HasValue());
		return world.ComputeWorldTransform(animator) * *model;
	}

	glm::vec3 JointAt(World& world, Entity animator, std::string_view joint)
	{
		return glm::vec3(JointWorld(world, animator, joint)[3]);
	}

	IKLimb Limb(std::string_view end, const glm::vec3& target)
	{
		IKLimb limb;
		limb.End = end;
		limb.Target.Position = target;
		return limb;
	}

	std::vector<IKLimb>& Limbs(Entity animator)
	{
		return animator.HasComponent<TwoBoneIKComponent>() ? animator.GetComponent<TwoBoneIKComponent>().Limbs
														   : animator.AddComponent<TwoBoneIKComponent>().Limbs;
	}

	bool Mentions(const std::vector<std::string>& problems, std::string_view text)
	{
		return std::ranges::any_of(
			problems, [&](const std::string& problem) { return problem.find(text) != std::string::npos; });
	}

	// A second instance of the rig, its root placed at `position`.
	Entity AddRig(AnimationScene& scene, const glm::vec3& position)
	{
		const Result<Entity> root = ModelUtils::Instantiate(*scene.Scene, *scene.Source);
		REQUIRE(root.HasValue());
		Entity(*root).GetComponent<TransformComponent>().Translation = position;
		std::vector<Entity> pending{ *root };
		while (!pending.empty())
		{
			const Entity next = pending.back();
			pending.pop_back();
			if (Entity(next).HasComponent<AnimatorComponent>())
			{
				return next;
			}
			for (const Entity child : scene.Scene->GetChildren(next))
			{
				pending.push_back(child);
			}
		}
		FAIL("no animator in the instance");
		return {};
	}
}

TEST_CASE("Animation: two-bone IK brings the hand to its target, on placed, scaled and mirrored characters")
{
	for (const glm::vec3 scale : { glm::vec3(1.0f), glm::vec3(2.5f), glm::vec3(-1.0f, 1.0f, 1.0f),
	                               glm::vec3(0.5f, 2.0f, 1.5f), glm::vec3(-2.0f, 1.0f, 0.5f) })
	{
		AnimationScene scene;
		TransformComponent& transform = scene.Animator.GetComponent<TransformComponent>();
		transform.Translation = { 3.0f, -1.0f, 2.0f };
		transform.Rotation = Turned({ 0.0f, 1.0f, 0.0f }, 70.0f);
		transform.Scale = scale;
		scene.Play("walk");
		// A target the arm can reach: a point of the character's space, taken into the world.
		const glm::vec3 wanted =
			glm::vec3(scene.Scene->ComputeWorldTransform(scene.Animator) * glm::vec4(0.45f, 1.3f, 0.2f, 1.0f));
		IKLimb limb = Limb("Hand.L", wanted);
		limb.Target.Rotation = Turned({ 1.0f, 0.0f, 0.0f }, 40.0f);
		limb.RotationWeight = 1.0f;
		Limbs(scene.Animator).push_back(limb);
		scene.Step(3, 0.1f);
		INFO("scale ", scale.x, " ", scale.y, " ", scale.z);
		CHECK(glm::length(JointAt(*scene.Scene, scene.Animator, "Hand.L") - wanted) <= 1e-4f);
		// Lengths never change.
		CHECK(glm::length(scene.Local("LowerArm.L").Translation - glm::vec3(0.28f, 0.0f, 0.0f)) <= 1e-5f);
		CHECK(glm::length(scene.Local("Hand.L").Translation - glm::vec3(0.26f, 0.0f, 0.0f)) <= 1e-5f);
		if (std::abs(scale.x) == scale.y)
		{
			glm::vec3 translation(0.0f);
			glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
			glm::vec3 size(1.0f);
			REQUIRE(
				DecomposeTransform(JointWorld(*scene.Scene, scene.Animator, "Hand.L"), translation, rotation, size));
			CHECK(SameRotation(rotation, limb.Target.Rotation, 1e-3f));
		}
		CHECK(scene.Scene->GetProblems().empty());
	}
}

TEST_CASE("Animation: the weight of IK goes from the pose to the solved one, and 0 leaves it bit for bit")
{
	AnimationScene plain;
	AnimationScene scene;
	plain.Play("walk");
	scene.Play("walk");
	IKLimb limb = Limb("Foot.L", { 0.3f, 0.3f, 0.3f });
	limb.RotationWeight = 1.0f;
	limb.Weight = 0.0f;
	Limbs(scene.Animator).push_back(limb);
	plain.Step(3, 0.1f);
	scene.Step(3, 0.1f);
	const PoseComponent& without = plain.Animator.GetComponent<PoseComponent>();
	const PoseComponent& with = scene.Animator.GetComponent<PoseComponent>();
	CHECK(std::ranges::equal(with.Rotations, without.Rotations, [](const glm::quat& a, const glm::quat& b) {
		return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
	}));

	Limbs(scene.Animator)[0].Weight = 1.0f;
	scene.Step(1, 0.0f);
	const glm::quat solved = scene.Local("UpperLeg.L").Rotation;
	const glm::quat animated = plain.Local("UpperLeg.L").Rotation;
	CHECK(glm::length(JointAt(*scene.Scene, scene.Animator, "Foot.L") - limb.Target.Position) <= 1e-4f);
	Limbs(scene.Animator)[0].Weight = 0.5f;
	scene.Step(1, 0.0f);
	CHECK(SameRotation(scene.Local("UpperLeg.L").Rotation, glm::slerp(animated, solved, 0.5f)));
}

TEST_CASE("Animation: a target that hangs on parents and joints is where it is in this tick")
{
	AnimationScene scene;
	World& world = *scene.Scene;
	Entity cart = world.CreateEntity("Cart");
	cart.AddComponent<TransformComponent>();
	Entity handle = world.CreateEntity("Handle");
	handle.AddComponent<TransformComponent>().Translation = { 0.4f, 1.2f, 0.25f };
	REQUIRE(world.SetParent(handle, cart).HasValue());

	IKLimb limb = Limb("Hand.L", glm::vec3(0.0f));
	limb.Target.Entity = handle.GetUUID();
	Limbs(scene.Animator).push_back(limb);
	for (int tick = 1; tick <= 5; ++tick)
	{
		// Moved now: the WorldTransforms still hold the last tick's places.
		cart.GetComponent<TransformComponent>().Translation = { 0.0f, 0.02f * static_cast<float>(tick), 0.0f };
		scene.Step(1);
		const glm::vec3 wanted = glm::vec3(world.ComputeWorldTransform(handle)[3]);
		CHECK(glm::length(JointAt(world, scene.Animator, "Hand.L") - wanted) <= 1e-4f);
	}

	// The other hand holds something that hangs on the first: it sees the first hand as solved in this tick, although
	// the BoneAttachmentSystem has not moved it yet.
	Entity grip = world.CreateEntity("Grip");
	grip.AddComponent<TransformComponent>();
	BoneAttachmentComponent& attachment = grip.AddComponent<BoneAttachmentComponent>();
	attachment.Animator = scene.Animator.GetUUID();
	attachment.Joint = "Hand.L";
	attachment.Translation = { -0.3f, 0.0f, 0.0f };
	IKLimb other = Limb("Hand.R", glm::vec3(0.0f));
	other.Target.Entity = grip.GetUUID();
	other.Target.Position = { 0.0f, 0.05f, 0.0f };
	Limbs(scene.Animator).push_back(other);
	Limbs(scene.Animator)[0].Target.Entity = UUID();
	for (const glm::vec3 place : { glm::vec3(0.3f, 1.3f, 0.3f), glm::vec3(0.1f, 1.2f, 0.3f) })
	{
		Limbs(scene.Animator)[0].Target.Position = place;
		scene.Step(1);
		const glm::vec3 wanted = glm::vec3(world.ComputeWorldTransform(grip) * glm::vec4(0.0f, 0.05f, 0.0f, 1.0f));
		CHECK(glm::length(JointAt(world, scene.Animator, "Hand.R") - wanted) <= 1e-4f);
		CHECK(glm::length(JointAt(world, scene.Animator, "Hand.L") - place) <= 1e-4f);
	}
	CHECK(world.GetProblems().empty());
}

TEST_CASE("Animation: a character that reaches for another is solved after it, in a circle by UUID")
{
	for (const bool firstReaches : { false, true })
	{
		AnimationScene scene;
		World& world = *scene.Scene;
		const Entity second = AddRig(scene, { 0.0f, 0.0f, 0.9f });
		Entity giver = scene.Animator;
		Entity taker = second;
		if ((taker.GetUUID() < giver.GetUUID()) != firstReaches)
		{
			std::swap(giver, taker);
		}
		const auto handOf = [&](Entity animator, const char* name) {
			Entity prop = world.CreateEntity(name);
			prop.AddComponent<TransformComponent>();
			BoneAttachmentComponent& attachment = prop.AddComponent<BoneAttachmentComponent>();
			attachment.Animator = animator.GetUUID();
			attachment.Joint = "Hand.L";
			return prop;
		};
		const Entity given = handOf(giver, "Given");
		const glm::vec3 origin = glm::vec3(world.ComputeWorldTransform(giver)[3]);
		const glm::vec3 offered = origin + glm::vec3(0.3f, 1.3f, giver == scene.Animator ? 0.45f : -0.45f);
		Limbs(giver).push_back(Limb("Hand.L", offered));
		IKLimb take = Limb("Hand.L", glm::vec3(0.0f));
		take.Target.Entity = given.GetUUID();
		Limbs(taker).push_back(take);
		scene.Step(1);
		INFO("taker has the smaller UUID: ", firstReaches);
		CHECK(glm::length(JointAt(world, taker, "Hand.L") - JointAt(world, giver, "Hand.L")) <= 1e-4f);
		CHECK(glm::length(JointAt(world, giver, "Hand.L") - offered) <= 1e-4f);

		// Each for the other's hand: the one with the smaller UUID goes first, and sees the other's clips only.
		const Entity taken = handOf(taker, "Taken");
		Limbs(giver)[0].Target.Entity = taken.GetUUID();
		Limbs(giver)[0].Target.Position = glm::vec3(0.0f);
		const bool giverFirst = giver.GetUUID() < taker.GetUUID();
		const Entity early = giverFirst ? giver : taker;
		const Entity late = giverFirst ? taker : giver;
		scene.Step(2);
		CHECK(glm::length(JointAt(world, late, "Hand.L") - JointAt(world, early, "Hand.L")) <= 1e-4f);
		CHECK(world.GetProblems().empty());
	}
}

TEST_CASE("Animation: what goes from hand to hand along a line of characters arrives in one tick")
{
	AnimationScene scene;
	World& world = *scene.Scene;
	std::vector<Entity> line{ scene.Animator };
	for (int index = 1; index < 9; ++index)
	{
		line.push_back(AddRig(scene, { 0.0f, 0.0f, 0.0f }));
	}
	// Their UUIDs are random, so the line runs through all orders of solving.
	std::vector<Entity> props;
	for (size_t index = 0; index < line.size(); ++index)
	{
		Entity prop = world.CreateEntity("Prop");
		prop.AddComponent<TransformComponent>();
		BoneAttachmentComponent& attachment = prop.AddComponent<BoneAttachmentComponent>();
		attachment.Animator = line[index].GetUUID();
		attachment.Joint = "Hand.L";
		attachment.Translation = { -0.02f, 0.0f, 0.0f }; // towards the arm: a circle must not run out of reach
		props.push_back(prop);
	}
	const glm::vec3 offered(0.4f, 1.3f, 0.3f);
	Limbs(line[0]).push_back(Limb("Hand.L", offered));
	for (size_t index = 1; index < line.size(); ++index)
	{
		IKLimb limb = Limb("Hand.L", glm::vec3(0.0f));
		limb.Target.Entity = props[index - 1].GetUUID();
		Limbs(line[index]).push_back(limb);
	}
	scene.Step(1);
	for (size_t index = 1; index < line.size(); ++index)
	{
		const glm::vec3 wanted = glm::vec3(world.ComputeWorldTransform(props[index - 1])[3]);
		CHECK(glm::length(JointAt(world, line[index], "Hand.L") - wanted) <= 1e-4f);
	}

	// Closed to a circle: only the one with the smallest UUID does not see the other's hand in this tick.
	Limbs(line[0])[0].Target.Position = glm::vec3(0.0f);
	Limbs(line[0])[0].Target.Entity = props.back().GetUUID();
	scene.Step(1);
	const auto first = std::ranges::min_element(line, {}, [](const Entity& entity) { return entity.GetUUID(); });
	for (size_t index = 0; index < line.size(); ++index)
	{
		if (line[index] != *first)
		{
			const Entity prop = props[(index + props.size() - 1) % props.size()];
			const glm::vec3 wanted = glm::vec3(world.ComputeWorldTransform(prop)[3]);
			CHECK(glm::length(JointAt(world, line[index], "Hand.L") - wanted) <= 1e-4f);
		}
	}
	CHECK(world.GetProblems().empty());
}

TEST_CASE("Animation: look-at, then chains, then limbs, after the overrides and before later ones")
{
	AnimationScene scene;
	World& world = *scene.Scene;
	const glm::vec3 eye(1.0f, 2.0f, 1.0f);
	LookAtAim aim;
	aim.Joints = { { "Head", 0.6f }, { "Chest", 0.4f } };
	aim.Target.Position = eye;
	aim.MaxAngle = 180.0f;
	scene.Animator.AddComponent<LookAtComponent>().Aims = { aim };
	// The chest turns, so the hand is placed after that.
	Limbs(scene.Animator).push_back(Limb("Hand.L", { 0.4f, 1.3f, 0.3f }));
	scene.Step(1);
	const glm::mat4 head = JointWorld(world, scene.Animator, "Head");
	CHECK(glm::dot(glm::normalize(glm::vec3(head[2])), glm::normalize(eye - glm::vec3(head[3]))) > 0.99999f);
	CHECK(glm::length(JointAt(world, scene.Animator, "Hand.L") - glm::vec3(0.4f, 1.3f, 0.3f)) <= 1e-4f);
	CHECK_FALSE(SameRotation(scene.Local("Chest").Rotation, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), 1e-3f));

	// An override made before the Animation phase is what IK starts from; joints IK does not turn keep it.
	JointOverride change;
	change.Joint = scene.Joint("UpperLeg.L");
	change.Rotation = Turned({ 1.0f, 0.0f, 0.0f }, -45.0f);
	REQUIRE(OverrideJoint(world, scene.Animator, change).HasValue());
	JointOverride neck;
	neck.Joint = scene.Joint("Neck");
	neck.Rotation = Turned({ 0.0f, 0.0f, 1.0f }, 30.0f);
	REQUIRE(OverrideJoint(world, scene.Animator, neck).HasValue());
	scene.Step(1);
	CHECK(SameRotation(scene.Local("UpperLeg.L").Rotation, *change.Rotation));
	CHECK(SameRotation(scene.Local("Neck").Rotation, *neck.Rotation));
	const glm::mat4 turned = JointWorld(world, scene.Animator, "Head");
	CHECK(glm::dot(glm::normalize(glm::vec3(turned[2])), glm::normalize(eye - glm::vec3(turned[3]))) > 0.99999f);
}

TEST_CASE("Animation: a chain reaches, keeps its limits, and follows its weight")
{
	AnimationScene scene;
	World& world = *scene.Scene;
	IKChainGoal chain;
	chain.Root = "Shoulder.L";
	chain.Tip = "Hand.L";
	chain.Target.Position = { 0.45f, 1.7f, 0.25f };
	chain.Iterations = 60;
	chain.Tolerance = 1e-4f;
	scene.Animator.AddComponent<ChainIKComponent>().Chains = { chain };
	scene.Step(1);
	CHECK(glm::length(JointAt(world, scene.Animator, "Hand.L") - chain.Target.Position) <= 2e-4f);

	ChainIKComponent& component = scene.Animator.GetComponent<ChainIKComponent>();
	component.Chains[0].Limits = {
		{ .Joint = "LowerArm.L", .HingeAxis = { 0.0f, 1.0f, 0.0f }, .MinAngle = -90.0f, .MaxAngle = 0.0f },
		{ .Joint = "Shoulder.L", .ConeAngle = 10.0f }
	};
	scene.Step(1);
	const glm::quat elbow = scene.Local("LowerArm.L").Rotation;
	CHECK(std::abs(elbow.x) <= 1e-5f);
	CHECK(std::abs(elbow.z) <= 1e-5f);
	CHECK(2.0f * std::atan2(elbow.y, elbow.w) <= 1e-4f);
	CHECK(glm::angle(scene.Local("Shoulder.L").Rotation) <= glm::radians(10.0f) + 1e-4f);
	CHECK(world.GetProblems().empty());

	component.Chains[0].Weight = 0.0f;
	scene.Step(1);
	CHECK(scene.Local("LowerArm.L").Rotation == glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
}

TEST_CASE("Animation: IK that cannot be is a problem; a target that went away or is disabled is none")
{
	AnimationScene scene;
	World& world = *scene.Scene;
	Entity ball = world.CreateEntity("Ball");
	ball.AddComponent<TransformComponent>().Translation = { 0.4f, 1.3f, 0.3f };
	IKLimb limb = Limb("Hand.L", glm::vec3(0.0f));
	limb.Target.Entity = ball.GetUUID();
	Limbs(scene.Animator).push_back(limb);
	scene.Step(1);
	CHECK(glm::length(JointAt(world, scene.Animator, "Hand.L") - glm::vec3(0.4f, 1.3f, 0.3f)) <= 1e-4f);
	const glm::quat rest(1.0f, 0.0f, 0.0f, 0.0f);
	world.SetEnabled(ball, false);
	scene.Step(1);
	CHECK(scene.Local("UpperArm.L").Rotation == rest);
	world.DestroyEntity(ball);
	scene.Step(1);
	CHECK(scene.Local("UpperArm.L").Rotation == rest);
	CHECK(world.GetProblems().empty());

	// Elements that are not filled in yet say nothing.
	Limbs(scene.Animator) = { IKLimb() };
	scene.Animator.AddComponent<ChainIKComponent>().Chains = { IKChainGoal() };
	scene.Animator.AddComponent<LookAtComponent>().Aims = { LookAtAim() };
	scene.Step(1);
	CHECK(world.GetProblems().empty());

	Limbs(scene.Animator) = { Limb("Hand.Q", glm::vec3(0.0f)), Limb("Hips", glm::vec3(1.0f)),
		                      Limb("Hand.L", glm::vec3(std::numeric_limits<float>::quiet_NaN())),
		                      Limb("Hand.R", glm::vec3(0.0f)), Limb("Foot.L", glm::vec3(0.0f)) };
	Limbs(scene.Animator)[3].Target.Entity = UUID(77);
	Limbs(scene.Animator)[4].Mid = "Head";
	IKChainGoal reversed;
	reversed.Root = "Hand.L";
	reversed.Tip = "UpperArm.L";
	IKChainGoal limited;
	limited.Root = "UpperArm.R";
	limited.Tip = "Hand.R";
	limited.Limits = { { .Joint = "Head" } };
	scene.Animator.GetComponent<ChainIKComponent>().Chains = { reversed, limited };
	LookAtAim apart;
	apart.Joints = { { "Head", 1.0f }, { "Hand.L", 1.0f } };
	scene.Animator.GetComponent<LookAtComponent>().Aims = { apart };
	Entity bare = world.CreateEntity("Bare");
	bare.AddComponent<TwoBoneIKComponent>();
	const std::vector<JointPose> before{ scene.Local("UpperArm.L"), scene.Local("UpperLeg.L") };
	scene.Step(3);
	const std::vector<std::string> problems = world.GetProblems();
	CHECK(problems.size() == 9);
	CHECK(Mentions(problems, "finds no joint 'Hand.Q'"));
	CHECK(Mentions(problems, "two joints above 'Hips'"));
	CHECK(Mentions(problems, "not finite"));
	CHECK(Mentions(problems, "that is not there"));
	CHECK(Mentions(problems, "needs 'Hips' above 'Head' above 'Foot.L'") == false);
	CHECK(Mentions(problems, "above 'Head' above 'Foot.L'"));
	CHECK(Mentions(problems, "root 'Hand.L' that is not above 'UpperArm.L'"));
	CHECK(Mentions(problems, "limits 'Head', which the chain does not turn"));
	CHECK(Mentions(problems, "not above its joint"));
	CHECK(Mentions(problems, "'Bare'"));
	CHECK(std::vector<JointPose>{ scene.Local("UpperArm.L"), scene.Local("UpperLeg.L") } == before);
}

TEST_CASE("Animation: IK whose target or character is at no place leaves the pose and says so")
{
	const float none = std::numeric_limits<float>::quiet_NaN();
	AnimationScene scene;
	World& world = *scene.Scene;
	Entity lost = world.CreateEntity("Lost");
	lost.AddComponent<TransformComponent>().Translation.y = none;
	IKLimb limb = Limb("Hand.L", glm::vec3(0.0f));
	limb.Target.Entity = lost.GetUUID();
	Limbs(scene.Animator) = { limb };
	scene.Step(1);
	const glm::quat rest(1.0f, 0.0f, 0.0f, 0.0f);
	CHECK(scene.Local("UpperArm.L").Rotation == rest);
	CHECK(world.GetProblems().size() == 1);
	CHECK(Mentions(world.GetProblems(), "has a target that is not finite"));

	// A character without a size is drawn as nothing and reaches for nothing.
	Limbs(scene.Animator) = { Limb("Hand.L", glm::vec3(0.4f, 1.3f, 0.3f)) };
	for (const glm::vec3 scale : { glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 1.0f), glm::vec3(none) })
	{
		scene.Animator.GetComponent<TransformComponent>().Scale = scale;
		scene.Step(1);
		CHECK(scene.Local("UpperArm.L").Rotation == rest);
	}
	scene.Animator.GetComponent<TransformComponent>().Scale = glm::vec3(1.0f);
	scene.Animator.GetComponent<TransformComponent>().Translation.x = none;
	scene.Step(1);
	CHECK(scene.Local("UpperArm.L").Rotation == rest);
	CHECK(world.GetProblems().size() == 1);
}

TEST_CASE("Animation: IK is part of the simulation: equal worlds, copies and hashes")
{
	const auto build = [](AnimationScene& scene) {
		Entity ball = scene.Scene->CreateEntity("Ball");
		ball.AddComponent<TransformComponent>().Translation = { 0.4f, 1.3f, 0.3f };
		IKLimb limb = Limb("Hand.L", glm::vec3(0.0f));
		limb.Target.Entity = ball.GetUUID();
		Limbs(scene.Animator).push_back(limb);
		LookAtAim aim;
		aim.Joints = { { "Head", 1.0f }, { "Neck", 1.0f } };
		aim.Target.Entity = ball.GetUUID();
		scene.Animator.AddComponent<LookAtComponent>().Aims = { aim };
		scene.Play("walk");
		return ball;
	};
	AnimationScene first;
	AnimationScene second;
	const Entity ball = build(first);
	build(second);
	const uint64_t before = first.Scene->ComputeStateHash();
	first.Step(2);
	second.Step(2);
	// Two scenes made alike differ only in their UUIDs, which the hash covers: compare their poses.
	CHECK(
		first.Animator.GetComponent<PoseComponent>().Rotations
		== second.Animator.GetComponent<PoseComponent>().Rotations);
	CHECK(first.Scene->ComputeStateHash() != before);

	const Scope<World> copy = World::Copy(*first.Scene);
	first.Start(*copy);
	CHECK(copy->ComputeStateHash() == first.Scene->ComputeStateHash());
	// The copy knows the target was there: when it goes, that is no problem in either.
	first.Scene->DestroyEntity(ball);
	copy->DestroyEntity(copy->FindEntityByName("Ball"));
	for (int tick = 0; tick < 4; ++tick)
	{
		first.Step(1);
		copy->Tick(TimeStep(0.25f), SimulationMode::Play);
		REQUIRE(copy->ComputeStateHash() == first.Scene->ComputeStateHash());
	}
	CHECK(first.Scene->GetProblems().empty());
	CHECK(copy->GetProblems().empty());
}

TEST_CASE("Animation: IK while its targets and characters are moved about, disabled and destroyed")
{
	AnimationScene scene;
	World& world = *scene.Scene;
	std::vector<UUID> characters{ scene.Animator.GetUUID() };
	characters.push_back(AddRig(scene, { 0.6f, 0.0f, 0.0f }).GetUUID());
	characters.push_back(AddRig(scene, { 0.0f, 0.0f, 0.7f }).GetUUID());
	std::vector<UUID> props;
	for (size_t index = 0; index < 6; ++index)
	{
		Entity prop = world.CreateEntity("Prop");
		prop.AddComponent<TransformComponent>().Translation = { 0.1f * static_cast<float>(index), 1.2f, 0.3f };
		// Some hang on the very joints that reach for them.
		if (index % 2 == 0)
		{
			BoneAttachmentComponent& attachment = prop.AddComponent<BoneAttachmentComponent>();
			attachment.Animator = characters[index / 2];
			attachment.Joint = "Hand.L";
			attachment.Translation = { 0.05f, 0.02f, 0.0f };
		}
		props.push_back(prop.GetUUID());
	}
	for (size_t index = 0; index < characters.size(); ++index)
	{
		Entity character = world.TryGetEntity(characters[index]);
		IKLimb left = Limb("Hand.L", glm::vec3(0.0f));
		left.Target.Entity = props[index * 2];
		IKLimb right = Limb("Hand.R", glm::vec3(0.0f));
		right.Target.Entity = props[(index * 2 + 3) % props.size()];
		Limbs(character) = { left, right };
		LookAtAim aim;
		aim.Joints = { { "Head", 1.0f } };
		aim.Target.Entity = props[(index * 2 + 2) % props.size()];
		character.AddComponent<LookAtComponent>().Aims = { aim };
	}
	const Scope<World> copy = World::Copy(world);
	scene.Start(*copy);

	Random random(41);
	const auto toggle = [](World& target, UUID id) {
		if (const Entity entity = target.TryGetEntity(id); entity)
		{
			target.SetEnabled(entity, !target.IsEnabled(entity));
		}
	};
	for (int tick = 0; tick < 240; ++tick)
	{
		const int action = random.RangeInt(0, 9);
		const UUID prop = props[static_cast<size_t>(random.RangeInt(0, 5))];
		const UUID other = props[static_cast<size_t>(random.RangeInt(0, 5))];
		const UUID character = characters[static_cast<size_t>(random.RangeInt(0, 2))];
		for (World* target : { &world, copy.get() })
		{
			Entity moved = target->TryGetEntity(prop);
			switch (action)
			{
				case 0:
					toggle(*target, prop);
					break;
				case 1:
					toggle(*target, character);
					break;
				case 2:
				case 3:
				{
					// Below another prop, a character or nothing; what would be a circle is refused.
					const Entity parent = target->TryGetEntity(action == 2 ? other : character);
					if (moved && parent)
					{
						(void)target->SetParent(moved, parent);
					}
					break;
				}
				case 4:
					if (moved)
					{
						REQUIRE(target->SetParent(moved, {}).HasValue());
					}
					break;
				case 5:
					if (moved && tick > 180)
					{
						target->DestroyEntity(moved);
					}
					break;
				default:
					break;
			}
			target->Tick(TimeStep(1.0f / 60.0f), SimulationMode::Play);
		}
		REQUIRE(copy->ComputeStateHash() == world.ComputeStateHash());
		for (const UUID id : characters)
		{
			const Entity entity = world.TryGetEntity(id);
			REQUIRE(entity);
			for (const glm::quat& rotation : Entity(entity).GetComponent<PoseComponent>().Rotations)
			{
				REQUIRE(std::abs(glm::length(rotation) - 1.0f) < 1e-3f);
			}
		}
	}
	CHECK(world.GetProblems() == copy->GetProblems());
	CHECK(world.GetProblems().empty());
}

TEST_CASE("Animation: edit mode previews IK without changing the scene")
{
	AnimationScene scene;
	World& world = *scene.Scene;
	const glm::vec3 target(0.4f, 1.3f, 0.3f);
	Limbs(scene.Animator).push_back(Limb("Hand.L", target));
	const TransformComponent authored = scene.Animator.GetComponent<TransformComponent>();
	scene.Step(1, 0.25f, SimulationMode::Edit);
	CHECK(glm::length(JointAt(world, scene.Animator, "Hand.L") - target) <= 1e-4f);
	Limbs(scene.Animator)[0].Target.Position.y = 1.6f;
	scene.Step(1, 0.25f, SimulationMode::Edit);
	CHECK(glm::length(JointAt(world, scene.Animator, "Hand.L") - glm::vec3(0.4f, 1.6f, 0.3f)) <= 1e-4f);
	CHECK(scene.Animator.GetComponent<TransformComponent>().Translation == authored.Translation);
	Limbs(scene.Animator).clear();
	scene.Step(1, 0.25f, SimulationMode::Edit);
	CHECK(scene.Local("UpperArm.L").Rotation == glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
}

TEST_CASE("Animation: the targets of a duplicated character are the duplicate's own")
{
	AnimationScene scene;
	World& world = *scene.Scene;
	Entity ball = world.CreateEntity("Ball");
	ball.AddComponent<TransformComponent>().Translation = { 0.4f, 1.3f, 0.3f };
	REQUIRE(world.SetParent(ball, scene.Animator).HasValue());
	IKLimb limb = Limb("Hand.L", glm::vec3(0.0f));
	limb.Target.Entity = ball.GetUUID();
	limb.Pole = limb.Target;
	limb.UsePole = true;
	Limbs(scene.Animator).push_back(limb);

	const std::vector<EntityData> data = CaptureSubtree(world, scene.Animator);
	const Result<std::vector<Entity>> copies = SpawnEntities(world, data, { .Ids = UUIDMode::FromWorld, .Parent = {} });
	REQUIRE(copies.HasValue());
	const Entity copy = copies->front();
	const Entity copiedBall =
		*std::ranges::find_if(*copies, [](const Entity& entity) { return Entity(entity).GetName() == "Ball"; });
	const IKLimb& copied = Entity(copy).GetComponent<TwoBoneIKComponent>().Limbs.at(0);
	CHECK(copied.Target.Entity == copiedBall.GetUUID());
	CHECK(copied.Pole.Entity == copiedBall.GetUUID());
	CHECK(copied.UsePole);
	CHECK(copied.End == "Hand.L");
}

namespace
{
	JointOverride Offset(
		AnimationScene& scene, std::string_view joint, const std::optional<glm::vec3>& translation,
		const std::optional<glm::quat>& rotation = {})
	{
		JointOverride change;
		change.Joint = scene.Joint(joint);
		change.Translation = translation;
		change.Rotation = rotation;
		change.Offset = true;
		return change;
	}

	IKLimb LimbFromPose(std::string_view end, const glm::vec3& offset = glm::vec3(0.0f))
	{
		IKLimb limb = Limb(end, offset);
		limb.FromPose = true;
		limb.RotationWeight = 1.0f;
		return limb;
	}

	// Whether two animators have the same pose, bit for bit but for the sign of a zero.
	bool SamePose(Entity a, Entity b)
	{
		const PoseComponent& first = a.GetComponent<PoseComponent>();
		const PoseComponent& second = b.GetComponent<PoseComponent>();
		return first.Translations == second.Translations && first.Rotations == second.Rotations
			&& first.Scales == second.Scales;
	}

	void CheckSamePlace(const glm::mat4& a, const glm::mat4& b, float tolerance)
	{
		for (int column = 0; column < 4; ++column)
		{
			CHECK(glm::length(a[column] - b[column]) <= tolerance);
		}
	}
}

TEST_CASE("Animation: a joint is offset on top of its pose, after the overrides, for one tick")
{
	AnimationScene plain;
	AnimationScene scene;
	plain.Play("walk");
	scene.Play("walk");
	const auto offset = [&](const JointOverride& change) {
		REQUIRE(OverrideJoint(*scene.Scene, scene.Animator, change).HasValue());
	};
	const auto model = [](AnimationScene& from, std::string_view joint) {
		return JointWorld(*from.Scene, from.Animator, joint);
	};
	const glm::quat turn = Turned({ 0.0f, 0.0f, 1.0f }, 25.0f);
	plain.Step(1, 0.1f);
	offset(Offset(scene, "Hips", glm::vec3(0.1f, -0.2f, 0.05f)));
	offset(Offset(scene, "LowerArm.L", glm::vec3(0.0f, 0.03f, 0.02f), turn));
	scene.Step(1, 0.1f);
	// The hips and all below them moved; the lower arm moved and turned in the animator's space, whatever its parents
	// do.
	const glm::mat4 lowered = glm::translate(glm::mat4(1.0f), { 0.1f, -0.2f, 0.05f });
	CheckSamePlace(model(scene, "Foot.R"), lowered * model(plain, "Foot.R"), 1e-5f);
	const glm::mat4 before = lowered * model(plain, "LowerArm.L");
	const glm::vec3 joint = glm::vec3(before[3]);
	const glm::mat4 turned = glm::translate(glm::mat4(1.0f), joint + glm::vec3(0.0f, 0.03f, 0.02f))
		* glm::mat4_cast(turn) * glm::translate(glm::mat4(1.0f), -joint) * before;
	CheckSamePlace(model(scene, "LowerArm.L"), turned, 1e-5f);

	// They add up, count for one tick, and one of nothing changes nothing.
	plain.Step(1, 0.1f);
	offset(Offset(scene, "Head", glm::vec3(0.0f, 0.1f, 0.0f), turn));
	offset(Offset(scene, "Head", glm::vec3(0.0f, 0.1f, 0.0f), turn));
	scene.Step(1, 0.1f);
	CheckSamePlace(model(scene, "Hips"), model(plain, "Hips"), 0.0f);
	CHECK(glm::length(glm::vec3(model(scene, "Head")[3] - model(plain, "Head")[3]) - glm::vec3(0, 0.2f, 0)) <= 1e-5f);
	CheckSamePlace(
		glm::mat4(glm::mat3(model(scene, "Head"))),
		glm::mat4_cast(turn * turn) * glm::mat4(glm::mat3(model(plain, "Head"))), 1e-5f);
	plain.Step(1, 0.1f);
	offset(Offset(scene, "Hips", glm::vec3(0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f)));
	scene.Step(1, 0.1f);
	CHECK(SamePose(scene.Animator, plain.Animator));

	// An override made later in the same tick still comes first.
	offset(Offset(scene, "Hips", glm::vec3(0.0f, -0.2f, 0.0f)));
	JointOverride place;
	place.Joint = scene.Joint("Hips");
	place.Translation = glm::vec3(0.0f, 1.5f, 0.0f);
	offset(place);
	scene.Step(1, 0.1f);
	CHECK(glm::length(scene.Local("Hips").Translation - glm::vec3(0.0f, 1.3f, 0.0f)) <= 1e-6f);

	// Edit mode shows the pose without them, as without other overrides.
	AnimationScene edited;
	edited.Step(1, 0.1f, SimulationMode::Edit);
	const JointPose hips = edited.Local("Hips");
	REQUIRE(
		OverrideJoint(*edited.Scene, edited.Animator, Offset(edited, "Hips", glm::vec3(0.0f, -0.2f, 0.0f))).HasValue());
	edited.Step(1, 0.1f, SimulationMode::Edit);
	CHECK(edited.Local("Hips") == hips);
}

TEST_CASE("Animation: a limb with FromPose keeps the feet of a clip where they are while the hips move")
{
	for (const glm::vec3 scale : { glm::vec3(1.0f), glm::vec3(2.0f), glm::vec3(-1.5f, 1.5f, 1.5f) })
	{
		AnimationScene plain;
		AnimationScene scene;
		const auto prepare = [&](AnimationScene& each) {
			TransformComponent& transform = each.Animator.GetComponent<TransformComponent>();
			transform.Translation = { 3.0f, -1.0f, 2.0f };
			transform.Rotation = Turned({ 0.0f, 1.0f, 0.0f }, 70.0f);
			transform.Scale = scale;
			each.Play("walk");
		};
		prepare(plain);
		prepare(scene);
		// The left foot stays where the clip has it, the right one stands higher, tilted about an axis of the world.
		const glm::quat tilt = Turned({ 1.0f, 0.0f, 0.0f }, 20.0f);
		Limbs(scene.Animator) = { LimbFromPose("Foot.L"), LimbFromPose("Foot.R", { 0.0f, 0.05f, 0.0f }) };
		Limbs(scene.Animator)[1].Target.Rotation = tilt;
		for (int tick = 0; tick < 10; ++tick)
		{
			REQUIRE(OverrideJoint(*scene.Scene, scene.Animator, Offset(scene, "Hips", glm::vec3(0.02f, -0.1f, 0.0f)))
			            .HasValue());
			plain.Step(1, 0.1f);
			scene.Step(1, 0.1f);
			INFO("tick ", tick, " scale ", scale.x);
			CheckSamePlace(
				JointWorld(*scene.Scene, scene.Animator, "Foot.L"), JointWorld(*plain.Scene, plain.Animator, "Foot.L"),
				2e-4f);
			const glm::mat4 right = JointWorld(*plain.Scene, plain.Animator, "Foot.R");
			const glm::mat4 actual = JointWorld(*scene.Scene, scene.Animator, "Foot.R");
			CHECK(glm::length(glm::vec3(actual[3] - right[3]) - glm::vec3(0.0f, 0.05f, 0.0f)) <= 1e-4f);
			CheckSamePlace(glm::mat4(glm::mat3(actual)), glm::mat4_cast(tilt) * glm::mat4(glm::mat3(right)), 2e-4f);
		}
		CHECK(scene.Scene->GetProblems().empty());
	}
}

TEST_CASE("Animation: a limb with FromPose that nothing moved leaves the clip bit for bit")
{
	AnimationScene plain;
	AnimationScene scene;
	plain.Play("walk");
	scene.Play("walk");
	Limbs(scene.Animator) = { LimbFromPose("Foot.L"), LimbFromPose("Foot.R"), LimbFromPose("Hand.L") };
	for (int tick = 0; tick < 5; ++tick)
	{
		plain.Step(1, 0.1f);
		scene.Step(1, 0.1f);
		CHECK(SamePose(scene.Animator, plain.Animator));
	}

	// A look-at that turns the chest takes the (bent) arm along; the hand stays where the clip and overrides have it.
	JointOverride bent;
	bent.Joint = scene.Joint("LowerArm.L");
	bent.Rotation = Turned({ 0.0f, 1.0f, 0.0f }, -80.0f);
	REQUIRE(OverrideJoint(*plain.Scene, plain.Animator, bent).HasValue());
	REQUIRE(OverrideJoint(*scene.Scene, scene.Animator, bent).HasValue());
	LookAtAim aim;
	aim.Joints = { { "Chest", 1.0f } };
	aim.Target.Position = { 1.0f, 1.5f, 2.0f };
	scene.Animator.AddComponent<LookAtComponent>().Aims = { aim };
	plain.Step(1, 0.1f);
	scene.Step(1, 0.1f);
	CHECK_FALSE(SameRotation(scene.Local("Chest").Rotation, plain.Local("Chest").Rotation, 0.1f));
	CheckSamePlace(
		JointWorld(*scene.Scene, scene.Animator, "Hand.L"), JointWorld(*plain.Scene, plain.Animator, "Hand.L"), 1e-4f);

	// It has no other target.
	CHECK(scene.Scene->GetProblems().empty());
	Limbs(scene.Animator)[0].Target.Entity = scene.Animator.GetUUID();
	Limbs(scene.Animator)[1].Target.Position.x = std::numeric_limits<float>::quiet_NaN();
	scene.Step(1, 0.1f);
	CHECK(Mentions(scene.Scene->GetProblems(), "FromPose and a target entity"));
	CHECK(Mentions(scene.Scene->GetProblems(), "not finite"));
}

TEST_CASE("Animation: offsets and limbs with FromPose in copies, hashes and edit mode")
{
	AnimationScene scene;
	scene.Play("walk");
	Limbs(scene.Animator) = { LimbFromPose("Foot.L", { 0.0f, 0.1f, 0.0f }) };
	scene.Step(2, 0.1f);
	const uint64_t settled = scene.Scene->ComputeStateHash();
	// An offset made between two ticks waits in the copy, too.
	REQUIRE(
		OverrideJoint(*scene.Scene, scene.Animator, Offset(scene, "Hips", glm::vec3(0.0f, -0.1f, 0.0f))).HasValue());
	const Scope<World> copy = World::Copy(*scene.Scene);
	scene.Start(*copy);
	CHECK(copy->ComputeStateHash() == settled);
	for (int tick = 0; tick < 3; ++tick)
	{
		scene.Step(1, 0.1f);
		copy->Tick(TimeStep(0.1f), SimulationMode::Play);
		REQUIRE(copy->ComputeStateHash() == scene.Scene->ComputeStateHash());
	}

	AnimationScene edited;
	edited.Step(1, 0.1f, SimulationMode::Edit);
	const glm::vec3 foot = JointAt(*edited.Scene, edited.Animator, "Foot.L");
	Limbs(edited.Animator) = { LimbFromPose("Foot.L", { 0.0f, 0.1f, 0.0f }) };
	edited.Step(2, 0.1f, SimulationMode::Edit);
	CHECK(glm::length(JointAt(*edited.Scene, edited.Animator, "Foot.L") - foot - glm::vec3(0.0f, 0.1f, 0.0f)) <= 1e-4f);
}
