#include <doctest/doctest.h>

#include "Animation/AnimationTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Asset/Prefab.h"
#include "Gambit/Renderer/Systems/RenderExtractionSystem.h"
#include "Gambit/Serialization/SceneSerializer.h"

#include <algorithm>
#include <cmath>
#include <map>

// What animators do at the edges of their time and of what they own.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	const glm::vec3 AxisY{ 0.0f, 1.0f, 0.0f };
	const PlayOptions OneSecondFade{ .Layer = {}, .Fade = 1.0f, .Loop = {}, .Speed = {} };

	// ConstantClips with a clip "spin" that turns A by 90 degrees about +Y in a second and says nothing else.
	GltfBuilder WithSpin()
	{
		GltfBuilder gltf = ConstantClips();
		const int time = gltf.Accessor<float>({ 0.0f, 1.0f }, GltfBuilder::Float, "SCALAR");
		const float half = std::sqrt(0.5f);
		const int rotation = gltf.Accessor<float>({ 0, 0, 0, 1, 0, half, 0, half }, GltfBuilder::Float, "VEC4");
		Json animation{ { "name", "spin" } };
		animation["samplers"] = Json::array({ Json{ { "input", time }, { "output", rotation } } });
		animation["channels"] =
			Json::array({ Json{ { "sampler", 0 }, { "target", { { "node", 1 }, { "path", "rotation" } } } } });
		gltf.Document["animations"].push_back(std::move(animation));
		return gltf;
	}

	std::string Text(World& scene)
	{
		const Result<std::string> text = SceneSerializer::Serialize(scene, {});
		REQUIRE(text.HasValue());
		return *text;
	}
}

TEST_CASE("Animation: a layer that is fading in fades out from where it is")
{
	AnimationScene scene(ConstantClips());
	scene.Play("two", OneSecondFade);
	scene.Step(2); // halfway from the rest pose to 3
	CHECK(scene.Local("A").Translation.x == doctest::Approx(1.5f));
	REQUIRE(StopLayer(*scene.Scene, scene.Animator, 0, 1.0f).HasValue());
	for (const float expected : { 1.125f, 0.75f, 0.375f, 0.0f })
	{
		scene.Step(1);
		CAPTURE(expected);
		CHECK(scene.Local("A").Translation.x == doctest::Approx(expected));
	}
	CHECK_FALSE(scene.Layer().Clip.IsValid());
}

TEST_CASE("Animation: a layer that is told to fade out every tick does so in time")
{
	AnimationScene scene(ConstantClips());
	scene.Play("two");
	scene.Step(1);
	for (int tick = 0; tick < 4; ++tick)
	{
		REQUIRE(StopLayer(*scene.Scene, scene.Animator, 0, 1.0f).HasValue());
		scene.Step(1);
	}
	CHECK(scene.Local("A").Translation.x == 0.0f);
	CHECK_FALSE(scene.Layer().Clip.IsValid());
	CHECK(StopLayer(*scene.Scene, scene.Animator, 0, 1.0f).HasValue());
	CHECK_FALSE(StopLayer(*scene.Scene, scene.Animator, 1, 1.0f).HasValue());
}

TEST_CASE("Animation: a clip played backwards starts at its end")
{
	AnimationScene scene;
	const auto backwards = [](bool loop, float fade) {
		return PlayOptions{ .Layer = {}, .Fade = fade, .Loop = loop, .Speed = -1.0f };
	};
	scene.Play("walk", backwards(false, 0.0f));
	CHECK(scene.Layer().Time == 1.0);
	scene.Step(1);
	CHECK(scene.Layer().Time == 0.75);
	scene.Step(4);
	CHECK(scene.Layer().Time == 0.0);

	scene.Play("walk", backwards(true, 0.0f));
	scene.Step(5);
	CHECK(scene.Layer().Time == 0.75);

	scene.Play("wave", backwards(false, 1.0f));
	const double duration = scene.Layer().Fade.Time;
	CHECK(duration > 0.0);
	scene.Step(1);
	CHECK(scene.Layer().Fade.Time == duration - 0.25);
}

TEST_CASE("Animation: time does not drift in a hundred thousand ticks")
{
	AnimationScene scene;
	scene.Play("walk");
	constexpr float Delta = 1.0f / 60.0f;
	constexpr int Ticks = 100'000;
	size_t events = 0;
	for (int tick = 0; tick < Ticks; ++tick)
	{
		scene.Step(1, Delta);
		events += scene.TickEvents().size();
	}
	const double total = Ticks * static_cast<double>(Delta);
	CHECK(std::abs(scene.Layer().Time - (total - std::floor(total))) < 1e-6);
	CHECK(events == 2 * 1666 + 1); // two steps in each of 1666 loops, and one in the loop begun
}

TEST_CASE("Animation: root motion takes the turn of a clip that only turns")
{
	AnimationScene scene(WithSpin());
	scene.Component().RootMotion = RootMotionMode::ApplyToTransform;
	scene.Play("spin", { .Layer = {}, .Fade = 0.0f, .Loop = false, .Speed = {} });
	scene.Step(4);
	CHECK(SameRotation(scene.Animator.GetComponent<TransformComponent>().Rotation, Turned(AxisY, 90.0f)));
	CHECK(SameRotation(scene.Local("A").Rotation, Turned(AxisY, 0.0f)));

	// Over a layer that moves: the turn of one and the movement of the other.
	AnimationScene layered;
	layered.Component().RootMotion = RootMotionMode::Extract;
	layered.Play("walk");
	layered.Step(1);
	const glm::vec3 step = layered.Animator.GetComponent<PoseComponent>().RootMotionTranslation;
	CHECK(step.z == doctest::Approx(0.3f));
}

TEST_CASE("Animation: root motion fades like the pose when the other clip says nothing about it")
{
	AnimationScene scene;
	scene.Component().RootMotion = RootMotionMode::Extract;
	scene.Play("walk"); // 0.3 forwards in a quarter second
	scene.Step(1);
	const auto moved = [&] { return scene.Animator.GetComponent<PoseComponent>().RootMotionTranslation.z; };
	CHECK(moved() == doctest::Approx(0.3f));
	scene.Play("wave", OneSecondFade); // moves an arm only
	for (const float share : { 0.75f, 0.5f, 0.25f, 0.0f })
	{
		scene.Step(1);
		CAPTURE(share);
		CHECK(moved() == doctest::Approx(0.3f * share));
	}
}

TEST_CASE("Animation: root motion of an armature that clips move above the joints")
{
	// Only B is a joint of the skin; a clip walks A, the node above it.
	GltfBuilder gltf = ConstantClips();
	gltf.Document["skins"][0]["joints"] = Json::array({ 2 });
	gltf.Document["meshes"][0]["primitives"][0]["attributes"]["JOINTS_0"] =
		gltf.Accessor<uint8_t>({ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, GltfBuilder::UnsignedByte, "VEC4");
	const int time = gltf.Accessor<float>({ 0.0f, 1.0f }, GltfBuilder::Float, "SCALAR");
	const int walked = gltf.Accessor<float>({ 0, 0, 0, 0, 0, 2 }, GltfBuilder::Float, "VEC3");
	Json animation{ { "name", "go" } };
	animation["samplers"] = Json::array({ Json{ { "input", time }, { "output", walked } } });
	animation["channels"] =
		Json::array({ Json{ { "sampler", 0 }, { "target", { { "node", 1 }, { "path", "translation" } } } } });
	gltf.Document["animations"].push_back(std::move(animation));
	AnimationScene scene(gltf);
	scene.Component().RootMotion = RootMotionMode::Extract;
	scene.Play("go");
	scene.Step(1);
	// The root motion joint is the first joint of the skin; what moves above it stays in the pose.
	CHECK(scene.Animator.GetComponent<PoseComponent>().RootMotionTranslation == glm::vec3(0.0f));
	CHECK(scene.Local("A").Translation.z == doctest::Approx(0.5f));
	scene.Component().RootMotionJoint = "A";
	scene.Step(1);
	CHECK(scene.Animator.GetComponent<PoseComponent>().RootMotionTranslation.z == doctest::Approx(0.5f));
	CHECK(scene.Local("A").Translation.z == doctest::Approx(0.0f));
}

TEST_CASE("Animation: overrides of a disabled animator do not pile up")
{
	AnimationScene scene(ConstantClips());
	scene.Play("two");
	scene.Step(1);
	scene.Scene->SetEnabled(scene.Animator, false);
	JointOverride change;
	change.Joint = scene.Joint("A");
	change.Translation = glm::vec3(9.0f, 0.0f, 0.0f);
	for (int tick = 0; tick < 10; ++tick)
	{
		REQUIRE(OverrideJoint(*scene.Scene, scene.Animator, change).HasValue());
		scene.Step(1);
	}
	CHECK(AnimationWorld::Find(*scene.Scene)->GetState(scene.Animator.GetUUID()).Overrides.empty());
	scene.Scene->SetEnabled(scene.Animator, true);
	scene.Step(1);
	CHECK(scene.Local("A").Translation.x == 3.0f);
}

TEST_CASE("Animation: a clip holds only what it has curves for of an entity, and gives it back")
{
	AnimationScene scene;
	const Entity spinner = scene.Scene->FindEntityByName("Spinner");
	auto& transform = scene.Scene->GetRegistry().get<TransformComponent>(spinner.GetHandle());
	const glm::vec3 scale = transform.Scale;
	scene.Play("idle"); // turns it
	scene.Step(1);
	transform.Translation = glm::vec3(5.0f, 6.0f, 7.0f);
	scene.Step(1);
	CHECK(SameRotation(transform.Rotation, Turned(AxisY, 90.0f)));
	CHECK(transform.Translation == glm::vec3(5.0f, 6.0f, 7.0f));
	CHECK(transform.Scale == scale);

	// Faded out it is where it was; stopped it is there at once.
	REQUIRE(StopLayer(*scene.Scene, scene.Animator, 0, 1.0f).HasValue());
	scene.Step(4);
	CHECK(SameRotation(transform.Rotation, Turned(AxisY, 0.0f)));
	scene.Play("idle");
	scene.Step(2);
	REQUIRE(StopLayer(*scene.Scene, scene.Animator, 0, 0.0f).HasValue());
	scene.Step(1);
	CHECK(SameRotation(transform.Rotation, Turned(AxisY, 0.0f)));
	CHECK(transform.Translation == glm::vec3(5.0f, 6.0f, 7.0f));

	// Then it is gameplay's again, and the next clip starts from what gameplay made of it.
	transform.Rotation = Turned(AxisY, 40.0f);
	scene.Step(1);
	CHECK(SameRotation(transform.Rotation, Turned(AxisY, 40.0f)));
	scene.Play("idle");
	scene.Layer().Weight = 0.5f;
	scene.Step(2);
	CHECK(SameRotation(transform.Rotation, Turned(AxisY, 65.0f))); // halfway from 40 to 90
	scene.Layer().Weight = 0.0f;
	scene.Step(1);
	CHECK(SameRotation(transform.Rotation, Turned(AxisY, 40.0f)));
	CHECK(AnimationWorld::Find(*scene.Scene)->GetState(scene.Animator.GetUUID()).Nodes.empty());

	// An entity that is gone is forgotten.
	scene.Layer().Weight = 1.0f;
	scene.Step(1);
	CHECK(AnimationWorld::Find(*scene.Scene)->GetState(scene.Animator.GetUUID()).Nodes.size() == 1);
	scene.Scene->DestroyEntity(spinner);
	scene.Step(1);
	CHECK(AnimationWorld::Find(*scene.Scene)->GetState(scene.Animator.GetUUID()).Nodes.empty());
}

TEST_CASE("Animation: a preview leaves the scene file and the simulation that starts from it as they were")
{
	AnimationScene scene;
	scene.Layer().Clip = scene.Clip("idle");
	scene.Layer().Time = 0.5;
	Entity spinner = scene.Scene->FindEntityByName("Spinner");
	const Entity torch = scene.Scene->FindEntityByName("Torch");
	const auto torchAt = [&] { return glm::vec3(torch.GetComponent<WorldTransformComponent>().Matrix[3]); };
	const std::string text = Text(*scene.Scene);
	const Scope<World> untouched = World::Copy(*scene.Scene);

	scene.Step(3, 0.25f, SimulationMode::Edit);
	const glm::vec3 previewed = torchAt();
	scene.Layer().Clip = scene.Clip("wave");
	scene.Step(3, 0.25f, SimulationMode::Edit);
	// The pose shows, props included...
	const glm::mat4 joint = *GetJointModel(*scene.Scene, scene.Animator, scene.Joint("Hand.R"));
	const Entity hand = scene.Scene->FindEntityByName("Hand.R");
	CHECK(NearlyEqual(hand.GetComponent<WorldTransformComponent>().Matrix, joint, 1e-5f));
	CHECK_FALSE(NearlyEqual(torchAt(), previewed, 1e-3f));
	// ...and nothing of it is in the scene.
	scene.Layer().Clip = scene.Clip("idle");
	scene.Step(1, 0.25f, SimulationMode::Edit);
	CHECK(Text(*scene.Scene) == text);

	// A copy that starts to play, as the editor makes it, is the one of the scene that was never previewed; also when
	// an animator that has shown a pose is disabled.
	const Scope<World> played = World::Copy(*scene.Scene);
	for (World* world : { played.get(), untouched.get() })
	{
		world->SetEnabled(world->FindEntityByName(scene.Animator.GetName()), false);
		world->BeginSimulation(1);
		scene.Start(*world);
		world->Tick(TimeStep(0.25f));
	}
	CHECK(played->ComputeStateHash() == untouched->ComputeStateHash());

	// What is moved while editing is where it starts from.
	spinner.GetComponent<TransformComponent>().Rotation = Turned(AxisY, 30.0f);
	scene.Layer().Weight = 0.5f;
	scene.Step(1, 0.25f, SimulationMode::Edit);
	scene.Layer().Time = 0.0;
	scene.Step(2);
	CHECK(SameRotation(spinner.GetComponent<TransformComponent>().Rotation, Turned(AxisY, 60.0f)));
}

TEST_CASE("Animation: a skeleton reloaded with other joints during an interrupted crossfade")
{
	// First with a third joint below B.
	GltfBuilder larger = ConstantClips();
	larger.Document["nodes"].push_back(Json{ { "name", "C" }, { "translation", { 0, 1, 0 } } });
	larger.Document["nodes"][2]["children"] = Json::array({ 4 });
	larger.Document["skins"][0]["joints"] = Json::array({ 1, 2, 4 });
	AnimationScene scene(larger);
	scene.Play("one");
	scene.Step(1);
	scene.Play("two", OneSecondFade);
	scene.Step(1);
	scene.Play("ten", OneSecondFade);
	scene.Step(1);
	REQUIRE(scene.Animator.GetComponent<PoseComponent>().Translations.size() == 3);

	scene.Project.Directory.WriteFile("Assets/T.gltf", ConstantClips().Text());
	REQUIRE(scene.Project.Assets.ReloadAsset(scene.Project.Assets.GetHandle(scene.Path)).HasValue());
	scene.Step(1);
	CHECK(scene.Animator.GetComponent<PoseComponent>().Translations.size() == 2);
	scene.Step(2);
	CHECK(scene.Local("A").Translation.x == 10.0f);
}

TEST_CASE("Animation: a skeleton reloaded without a joint that IK and an offset are for")
{
	GltfBuilder larger = ConstantClips();
	larger.Document["nodes"].push_back(Json{ { "name", "C" }, { "translation", { 0, 1, 0 } } });
	larger.Document["nodes"][2]["children"] = Json::array({ 4 });
	larger.Document["skins"][0]["joints"] = Json::array({ 1, 2, 4 });
	AnimationScene scene(larger);
	IKLimb& limb = scene.Animator.AddComponent<TwoBoneIKComponent>().Limbs.emplace_back();
	limb.End = "C";
	limb.FromPose = true;
	limb.Target.Position = { 0.1f, -0.5f, 0.0f };
	const glm::vec3 before = glm::vec3(GetJointModel(*scene.Scene, scene.Animator, 2)->operator[](3));
	scene.Step(1);
	const glm::vec3 moved = glm::vec3(GetJointModel(*scene.Scene, scene.Animator, 2)->operator[](3));
	CHECK(glm::length(moved - before - limb.Target.Position) <= 1e-4f);
	JointOverride offset;
	offset.Joint = scene.Joint("C");
	offset.Translation = glm::vec3(1.0f, 0.0f, 0.0f);
	offset.Offset = true;
	REQUIRE(OverrideJoint(*scene.Scene, scene.Animator, offset).HasValue());

	scene.Project.Directory.WriteFile("Assets/T.gltf", ConstantClips().Text());
	REQUIRE(scene.Project.Assets.ReloadAsset(scene.Project.Assets.GetHandle(scene.Path)).HasValue());
	scene.Step(2);
	CHECK(scene.Animator.GetComponent<PoseComponent>().Translations.size() == 2);
	REQUIRE(scene.Scene->GetProblems().size() == 1);
	CHECK(scene.Scene->GetProblems()[0].find("finds no joint 'C'") != std::string::npos);
}

TEST_CASE("Animation: a clip reloaded with other tracks moves what these name")
{
	AnimationScene scene(ConstantClips());
	scene.Play("one");
	scene.Step(2);
	REQUIRE(scene.Local("A").Translation.x == 1.0f);

	GltfBuilder changed = ConstantClips();
	changed.Document["animations"][0]["channels"][0]["target"]["node"] = 2;
	scene.Project.Directory.WriteFile("Assets/T.gltf", changed.Text());
	REQUIRE(scene.Project.Assets.ReloadAsset(scene.Project.Assets.GetHandle(scene.Path)).HasValue());
	scene.Step(1);
	CHECK(scene.Local("A").Translation.x == 0.0f);
	CHECK(scene.Local("B").Translation.x == 1.0f);
}

TEST_CASE("Animation: an animator that is disabled, stripped or destroyed while its mesh is drawn")
{
	AnimationScene scene;
	REQUIRE(scene.Scene->GetScheduler().AddSystem(CreateScope<RenderExtractionSystem>()).HasValue());
	const RenderScene& render = RenderExtractionSystem::Find(*scene.Scene)->GetRenderScene();
	// The mesh is not below the animator, so it stays when that goes.
	Entity body;
	for (const entt::entity handle : scene.Scene->View<SkinnedMeshComponent>())
	{
		body = Entity(handle, scene.Scene.get());
	}
	REQUIRE(body);
	REQUIRE(scene.Scene->SetParent(body, {}).HasValue());
	const auto poseOfBody = [&] {
		const auto item = std::ranges::find(render.DrawItems, body.GetUUID(), &RenderDrawItem::Entity);
		REQUIRE(item != render.DrawItems.end());
		return item->Pose;
	};
	scene.Play("walk");
	scene.Step(3);
	REQUIRE(poseOfBody() >= 0);

	// Disabled: it stands still where it was, also between the ticks.
	const std::vector<JointPose> last = render.Poses.at(0).Current;
	scene.Scene->SetEnabled(scene.Animator, false);
	scene.Step(2);
	REQUIRE(poseOfBody() >= 0);
	CHECK(render.Poses.at(0).Current == last);
	CHECK(render.Poses.at(0).Previous == last);

	// Without an Animator there is no pose: the renderer draws the mesh in its rest pose.
	scene.Scene->SetEnabled(scene.Animator, true);
	scene.Animator.RemoveComponent<AnimatorComponent>();
	scene.Step(1);
	CHECK(poseOfBody() == -1);
	CHECK_FALSE(scene.Animator.HasComponent<PoseComponent>());
	scene.Scene->DestroyEntity(scene.Animator);
	scene.Step(2);
	CHECK(poseOfBody() == -1);
	CHECK(render.Poses.empty());
	const std::span<const std::string> problems = AnimationWorld::Find(*scene.Scene)->GetProblems();
	CHECK(std::ranges::any_of(problems, [](const std::string& problem) {
		return problem.find("names no entity with an Animator") != std::string::npos;
	}));
}

TEST_CASE("Animation: every instance of a character in a prefab has meshes and props of its own")
{
	AnimationScene scene;
	const Entity root = scene.Scene->FindEntityByName(scene.Source->GetNodes()[0].Name);
	REQUIRE(root);
	const Result<Ref<Prefab>> prefab = PrefabUtils::CreateFromEntity(*scene.Scene, root);
	REQUIRE(prefab.HasValue());
	World world(scene.Project.Types.Registry);
	REQUIRE(PrefabUtils::Instantiate(world, **prefab).HasValue());
	REQUIRE(PrefabUtils::Instantiate(world, **prefab).HasValue());

	std::map<UUID, int> parts; // how many follow each animator
	for (const entt::entity handle : world.View<AnimatorComponent>())
	{
		parts[Entity(handle, &world).GetUUID()] = 0;
	}
	REQUIRE(parts.size() == 2);
	for (const entt::entity handle : world.View<SkinnedMeshComponent>())
	{
		++parts.at(world.GetRegistry().get<SkinnedMeshComponent>(handle).Animator);
	}
	for (const entt::entity handle : world.View<BoneAttachmentComponent>())
	{
		++parts.at(world.GetRegistry().get<BoneAttachmentComponent>(handle).Animator);
	}
	CHECK(parts.begin()->second > 1);
	CHECK(parts.begin()->second == parts.rbegin()->second);
}
