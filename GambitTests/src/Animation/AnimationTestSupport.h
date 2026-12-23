#pragma once

#include "Animation/GltfBuilder.h"
#include "Renderer/RendererTestSupport.h"

#include "Gambit/Animation/AnimationClip.h"
#include "Gambit/Animation/AnimationControl.h"
#include "Gambit/Animation/AnimationEvents.h"
#include "Gambit/Animation/AnimationSystem.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/Systems/TransformSystem.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Renderer/Model.h"
#include "Gambit/Renderer/ModelUtils.h"

#include <doctest/doctest.h>

#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace Gambit::Tests
{
	// A world with one instance of a model and the animation running, stepped by hand.
	struct AnimationScene
	{
		RendererProject Project;
		Scope<World> Scene;
		Ref<Model> Source;
		Entity Animator;
		std::string Path;

		// The test rig (tools/gen_test_gltf.py).
		AnimationScene()
		{
			Project.CopyTestAsset("Models/Rig.glb", "Assets/Rig.glb");
			Project.CopyTestAsset("Models/Rig.ganim", "Assets/Rig.ganim");
			Load("Assets/Rig.glb");
		}

		explicit AnimationScene(const GltfBuilder& document)
		{
			Project.Directory.WriteFile("Assets/T.gltf", document.Text());
			Load("Assets/T.gltf");
		}

		void Load(const char* path)
		{
			Path = path;
			Project.Assets.Scan();
			Source = Project.Assets.GetAsset<Model>(Project.Assets.GetHandle(path));
			REQUIRE(Source != nullptr);
			Scene = CreateScope<World>(Project.Types.Registry);
			REQUIRE(ModelUtils::Instantiate(*Scene, *Source).HasValue());
			REQUIRE(!Source->GetAnimators().empty());
			const int32_t node = Source->GetAnimators()[0].Node;
			REQUIRE(node >= 0);
			Animator = Scene->FindEntityByName(Source->GetNodes()[static_cast<size_t>(node)].Name);
			Start(*Scene);
		}

		void Start(World& world)
		{
			REQUIRE(world.GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
			REQUIRE(AttachAnimation(world, { &Project.Assets }).HasValue());
		}

		// The model's sub-asset of that key.
		[[nodiscard]] UUID Handle(std::string_view key)
		{
			for (const AssetRecord& record : Project.Assets.GetRegistry().ListSubAssets(Project.Assets.GetHandle(Path)))
			{
				if (record.SubAssetKey == key)
				{
					return record.Handle;
				}
			}
			FAIL("no sub-asset ", std::string(key));
			return {};
		}

		[[nodiscard]] UUID Clip(std::string_view name) { return Handle("AnimationClip/" + std::string(name)); }

		[[nodiscard]] AnimatorComponent& Component() { return Animator.GetComponent<AnimatorComponent>(); }
		[[nodiscard]] AnimationLayer& Layer(size_t index = 0) { return Component().Layers.at(index); }

		void Play(std::string_view clip, const PlayOptions& options = {})
		{
			REQUIRE(PlayClip(*Scene, Animator, Clip(clip), options).HasValue());
		}

		// `ticks` ticks of `seconds` each (a quarter second: clip times stay exact).
		void Step(int ticks = 1, float seconds = 0.25f, SimulationMode mode = SimulationMode::Play)
		{
			for (int tick = 0; tick < ticks; ++tick)
			{
				Scene->Tick(TimeStep(seconds), mode);
			}
		}

		[[nodiscard]] uint32_t Joint(std::string_view name)
		{
			const Result<uint32_t> joint = FindJoint(*Scene, Animator, name);
			REQUIRE_MESSAGE(joint.HasValue(), std::string(name));
			return *joint;
		}

		[[nodiscard]] JointPose Local(std::string_view name)
		{
			const Result<JointPose> pose = GetJointLocal(*Scene, Animator, Joint(name));
			REQUIRE(pose.HasValue());
			return *pose;
		}

		// The events the last tick emitted, as "name@time".
		[[nodiscard]] std::vector<std::string> TickEvents()
		{
			std::vector<std::string> names;
			for (const AnimationEvent& event : Scene->Events<AnimationEvent>().ViewCurrent())
			{
				names.push_back(event.Name);
			}
			return names;
		}
	};

	// A rotation about an axis, in degrees.
	inline glm::quat Turned(const glm::vec3& axis, float degrees)
	{
		const float half = degrees * std::numbers::pi_v<float> / 360.0f;
		const glm::vec3 v = axis * std::sin(half);
		return { std::cos(half), v.x, v.y, v.z };
	}

	// Whether two quaternions are the same rotation.
	inline bool SameRotation(const glm::quat& a, const glm::quat& b, float epsilon = 1e-4f)
	{
		const float sign = glm::dot(a, b) < 0.0f ? -1.0f : 1.0f;
		return std::abs(a.x - sign * b.x) <= epsilon && std::abs(a.y - sign * b.y) <= epsilon
			&& std::abs(a.z - sign * b.z) <= epsilon && std::abs(a.w - sign * b.w) <= epsilon;
	}

	// A skeleton of two joints ("A" with child "B" one above) with clips that hold A at x = the clip's value:
	// "one" (1), "two" (3), "ten" (10), and "both", which holds A at x = 5 and B's rotation at 90 degrees about Z.
	inline GltfBuilder ConstantClips()
	{
		GltfBuilder gltf;
		gltf.Document["nodes"] = Json::parse(R"([
			{ "name": "Root", "children": [ 1 ] },
			{ "name": "A", "children": [ 2 ] },
			{ "name": "B", "translation": [ 0, 1, 0 ] } ])");
		gltf.Document["skins"] = Json::parse(R"([ { "joints": [ 1, 2 ] } ])");
		const int positions = gltf.Accessor<float>({ 0, 0, 0, 1, 0, 0, 0, 1, 0 }, GltfBuilder::Float, "VEC3");
		const int joints =
			gltf.Accessor<uint8_t>({ 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 }, GltfBuilder::UnsignedByte, "VEC4");
		const int weights = gltf.Accessor<float>({ 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 }, GltfBuilder::Float, "VEC4");
		gltf.Document["meshes"] = Json::parse(R"([ { "name": "Tri", "primitives": [ { "attributes": {} } ] } ])");
		Json& attributes = gltf.Document["meshes"][0]["primitives"][0]["attributes"];
		attributes["POSITION"] = positions;
		attributes["JOINTS_0"] = joints;
		attributes["WEIGHTS_0"] = weights;
		gltf.Document["nodes"].push_back(Json{ { "name", "Body" }, { "mesh", 0 }, { "skin", 0 } });
		gltf.Document["nodes"][0]["children"].push_back(3);
		gltf.Document["scenes"] = Json::parse(R"([ { "nodes": [ 0 ] } ])");

		const int time = gltf.Accessor<float>({ 0.0f, 1.0f }, GltfBuilder::Float, "SCALAR");
		Json animations = Json::array();
		const auto translation = [&](float x) {
			return gltf.Accessor<float>({ x, 0, 0, x, 0, 0 }, GltfBuilder::Float, "VEC3");
		};
		for (const auto& [name, x] : { std::pair{ "one", 1.0f }, { "two", 3.0f }, { "ten", 10.0f }, { "both", 5.0f } })
		{
			Json animation{ { "name", name } };
			animation["samplers"] = Json::array({ Json{ { "input", time }, { "output", translation(x) } } });
			animation["channels"] =
				Json::array({ Json{ { "sampler", 0 }, { "target", { { "node", 1 }, { "path", "translation" } } } } });
			if (std::string_view(name) == "both")
			{
				const float half = std::sqrt(0.5f);
				const int rotation =
					gltf.Accessor<float>({ 0, 0, half, half, 0, 0, half, half }, GltfBuilder::Float, "VEC4");
				animation["samplers"].push_back(Json{ { "input", time }, { "output", rotation } });
				animation["channels"].push_back(
					Json{ { "sampler", 1 }, { "target", { { "node", 2 }, { "path", "rotation" } } } });
			}
			animations.push_back(std::move(animation));
		}
		gltf.Document["animations"] = std::move(animations);
		return gltf;
	}
}
