#include <doctest/doctest.h>

#include "Animation/AnimationTestSupport.h"

#include "Gambit/Animation/Components/AnimationComponents.h"

#include <chrono>
#include <cmath>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr int Characters = 100;
	constexpr uint32_t Joints = 50;
	constexpr int Keys = 31;

	// Every joint turns and moves, on a clock of its own.
	Ref<AnimationClip> MakeClip(std::string name, AssetHandle skeleton, float amplitude)
	{
		std::vector<AnimationTrack> tracks(Joints);
		for (uint32_t joint = 0; joint < Joints; ++joint)
		{
			AnimationTrack& track = tracks[joint];
			track.Joint = std::format("Joint{}", joint);
			track.Skeleton = skeleton;
			track.Translation = AnimationCurve{ Interpolation::Linear, 3, {}, {} };
			track.Rotation = AnimationCurve{ Interpolation::Linear, 4, {}, {} };
			for (int key = 0; key < Keys; ++key)
			{
				const float time = static_cast<float>(key) / static_cast<float>(Keys - 1);
				const float phase = time * 6.2831853f + static_cast<float>(joint);
				track.Translation->Times.push_back(time);
				track.Translation->Values.insert(
					track.Translation->Values.end(), { 0.0f, 0.1f, amplitude * 0.01f * std::sin(phase) });
				const glm::quat turn = Turned(glm::vec3(1, 0, 0), amplitude * 20.0f * std::sin(phase));
				track.Rotation->Times.push_back(time);
				track.Rotation->Values.insert(track.Rotation->Values.end(), { turn.x, turn.y, turn.z, turn.w });
			}
		}
		return CreateRef<AnimationClip>(std::move(name), std::move(tracks));
	}
}

// Always checks that the characters move; the time it reports is meaningful in Release.
TEST_CASE("Animation: a hundred characters of 50 joints with 3 layers (scale)" * doctest::test_suite("slow"))
{
	RendererProject project;
	const AssetHandle skeletonHandle(0x7100);
	std::vector<SkeletonJoint> joints(Joints);
	for (uint32_t joint = 0; joint < Joints; ++joint)
	{
		// Five chains of ten, from a common root.
		joints[joint].Name = std::format("Joint{}", joint);
		joints[joint].Parent = joint == 0 ? -1 : joint % 10 == 1 ? 0 : static_cast<int32_t>(joint) - 1;
		joints[joint].Rest.Translation = glm::vec3(0.0f, 0.1f, 0.0f);
	}
	project.Assets.RegisterBuiltinAsset(skeletonHandle, AssetType::Skeleton, "Test/Skeleton", [joints] {
		return Ref<Asset>(CreateRef<Skeleton>(joints));
	});
	std::vector<UUID> clips;
	for (int index = 0; index < 3; ++index)
	{
		const AssetHandle handle(0x7200 + static_cast<uint64_t>(index));
		project.Assets.RegisterBuiltinAsset(
			handle, AssetType::AnimationClip, std::format("Test/Clip{}", index), [skeletonHandle, index] {
				return Ref<Asset>(MakeClip(std::format("clip{}", index), skeletonHandle, 1.0f - 0.3f * index));
			});
		clips.push_back(handle);
	}

	World world(project.Types.Registry);
	REQUIRE(AttachAnimation(world, { &project.Assets }).HasValue());
	std::vector<Entity> characters;
	for (int character = 0; character < Characters; ++character)
	{
		Entity entity = world.CreateEntity(std::format("Character{}", character));
		entity.AddComponent<TransformComponent>();
		AnimatorComponent animator;
		animator.Skeleton = skeletonHandle;
		animator.Clips = clips;
		for (int layer = 0; layer < 3; ++layer)
		{
			AnimationLayer& added = animator.Layers.emplace_back();
			added.Name = std::format("Layer{}", layer);
			added.Clip = clips[static_cast<size_t>(layer)];
			added.Time = 0.01 * character;
			added.Weight = layer == 0 ? 1.0f : 0.5f;
		}
		animator.Layers[2].BlendMode = AnimationBlendMode::Additive;
		animator.Layers[1].Mask.Include = { "Joint11" };
		entity.AddComponent<AnimatorComponent>(std::move(animator));
		characters.push_back(entity);
	}
	world.Tick(TimeStep(1.0f / 60.0f));
	const PoseComponent first = characters.back().GetComponent<PoseComponent>();
	REQUIRE(first.Rotations.size() == Joints);

	const auto measure = [&world](const std::string& what) {
		constexpr int Ticks = 120;
		const auto start = std::chrono::steady_clock::now();
		for (int tick = 0; tick < Ticks; ++tick)
		{
			world.Tick(TimeStep(1.0f / 60.0f));
		}
		const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
		MESSAGE("100 characters, 50 joints, 3 layers, ", what, ": ", elapsed.count() / Ticks, " ms per tick");
	};
	measure("playing");
	CHECK(characters.back().GetComponent<PoseComponent>().Rotations != first.Rotations);

	// Layers that do not show, as an upper body that has nothing to do.
	for (Entity character : characters)
	{
		character.GetComponent<AnimatorComponent>().Layers[1].Weight = 0.0f;
		character.GetComponent<AnimatorComponent>().Layers[2].Weight = 0.0f;
	}
	measure("two of them of weight 0");

	for (Entity character : characters)
	{
		for (AnimationLayer& layer : character.GetComponent<AnimatorComponent>().Layers)
		{
			layer.Weight = 1.0f;
			layer.Playing = false;
		}
	}
	world.Tick(TimeStep(1.0f / 60.0f));
	const PoseComponent stopped = characters.back().GetComponent<PoseComponent>();
	measure("stopped");
	CHECK(characters.back().GetComponent<PoseComponent>().Rotations == stopped.Rotations);

	// Two limbs of IK each.
	for (Entity character : characters)
	{
		std::vector<IKLimb>& limbs = character.AddComponent<TwoBoneIKComponent>().Limbs;
		for (const char* end : { "Joint7", "Joint17" })
		{
			IKLimb& limb = limbs.emplace_back();
			limb.End = end;
			limb.Target.Position = { 0.1f, 0.5f, 0.2f };
		}
	}
	measure("stopped, two limbs of IK each");
	const Result<glm::mat4> hand = GetJointModel(world, characters.back(), 7);
	REQUIRE(hand.HasValue());
	CHECK(glm::length(glm::vec3((*hand)[3]) - glm::vec3(0.1f, 0.5f, 0.2f)) <= 1e-4f);
	CHECK(world.GetProblems().empty());
}
