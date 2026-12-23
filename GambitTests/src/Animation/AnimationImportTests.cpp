#include <doctest/doctest.h>

#include "Animation/GltfBuilder.h"
#include "TestSupport.h"

#include "Gambit/Animation/AnimationClip.h"
#include "Gambit/Animation/Components/AnimationComponents.h"
#include "Gambit/Animation/Skeleton.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Renderer/MeshSource.h"
#include "Gambit/Renderer/Model.h"
#include "Gambit/Renderer/ModelUtils.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr const char* RigPath = "Assets/Rig.glb";

	struct RigProject : RendererProject
	{
		Ref<Model> Rig;

		RigProject()
		{
			CopyTestAsset("Models/Rig.glb", RigPath);
			CopyTestAsset("Models/Rig.ganim", "Assets/Rig.ganim");
			Assets.Scan();
			Rig = Assets.GetAsset<Model>(Assets.GetHandle(RigPath));
			REQUIRE(Rig != nullptr);
		}

		template<typename T>
		[[nodiscard]] Ref<T> Sub(std::string_view key)
		{
			for (const AssetRecord& record : Assets.GetRegistry().ListSubAssets(Assets.GetHandle(RigPath)))
			{
				if (record.SubAssetKey == key)
				{
					return Assets.GetAsset<T>(record.Handle);
				}
			}
			return nullptr;
		}
	};

	Ref<Model> LoadDocument(RendererProject& project, const GltfBuilder& builder, const char* path = "Assets/T.gltf")
	{
		project.Directory.WriteFile(path, builder.Text());
		project.Assets.Scan();
		return project.Assets.GetAsset<Model>(project.Assets.GetHandle(path));
	}

	template<typename T>
	Ref<T> FirstSubAsset(RendererProject& project, const Model& model)
	{
		const std::vector<AssetHandle> handles = model.GetSubAssetHandles(T::StaticType);
		return handles.empty() ? nullptr : project.Assets.GetAsset<T>(handles.front());
	}

	const AnimationTrack* FindTrack(const AnimationClip& clip, std::string_view joint)
	{
		const auto found = std::ranges::find(clip.GetTracks(), joint, &AnimationTrack::Joint);
		return found != clip.GetTracks().end() ? &*found : nullptr;
	}

	bool Contains(const std::vector<std::string>& lines, std::string_view text)
	{
		return std::ranges::any_of(lines, [&](const std::string& line) { return line.find(text) != line.npos; });
	}

	// A triangle skinned by a two-joint chain below a plain node: nodes 0 Root (mesh node Body is node 3), 1 A, 2 B.
	// `edit` changes the document before the model is written.
	struct SkinnedTriangle
	{
		GltfBuilder Gltf;
		int Positions = 0;
		int Joints = 0;
		int Weights = 0;

		SkinnedTriangle()
		{
			Positions = Gltf.Accessor<float>({ 0, 0, 0, 1, 0, 0, 0, 1, 0 }, GltfBuilder::Float, "VEC3");
			Joints = Gltf.Accessor<uint8_t>({ 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0 }, GltfBuilder::UnsignedByte, "VEC4");
			Weights = Gltf.Accessor<float>({ 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0 }, GltfBuilder::Float, "VEC4");
			Gltf.Document["meshes"] = Json::parse(R"([ { "name": "Tri", "primitives": [ { "attributes": {} } ] } ])");
			Json& attributes = Gltf.Document["meshes"][0]["primitives"][0]["attributes"];
			attributes["POSITION"] = Positions;
			attributes["JOINTS_0"] = Joints;
			attributes["WEIGHTS_0"] = Weights;
			Gltf.Document["skins"] = Json::parse(R"([ { "joints": [ 1, 2 ] } ])");
			Gltf.Document["nodes"] = Json::parse(R"([
				{ "name": "Root", "children": [ 1, 3 ] },
				{ "name": "A", "translation": [ 0, 1, 0 ], "children": [ 2 ] },
				{ "name": "B", "translation": [ 0, 2, 0 ] },
				{ "name": "Body", "mesh": 0, "skin": 0 } ])");
			Gltf.Document["scenes"] = Json::parse(R"([ { "nodes": [ 0 ] } ])");
		}
	};
}

TEST_CASE("Animation: the test rig imports its skeleton, skin and weights")
{
	RigProject project;
	const Ref<Skeleton> skeleton = project.Sub<Skeleton>("Skeleton/Humanoid");
	REQUIRE(skeleton != nullptr);
	REQUIRE(skeleton->GetJointCount() == 21);
	const std::vector<SkeletonJoint>& joints = skeleton->GetJoints();
	// Parents first, whatever order the skin lists them in.
	CHECK(joints[0].Name == "Hips");
	CHECK(joints[0].Parent == -1);
	CHECK(skeleton->GetRootMotionJoint() == 0);
	for (size_t index = 1; index < joints.size(); ++index)
	{
		CHECK(joints[index].Parent >= 0);
		CHECK(joints[index].Parent < static_cast<int32_t>(index));
	}
	const auto parentName = [&](std::string_view name) {
		return joints[static_cast<size_t>(joints[*skeleton->FindJoint(name)].Parent)].Name;
	};
	CHECK(parentName("Hand.R") == "LowerArm.R");
	CHECK(parentName("UpperLeg.L") == "Hips");

	// In the rest pose every joint's skinning matrix is the identity: the inverse bind matrices are those of the file.
	std::vector<glm::mat4> model(joints.size());
	ComputeModelMatrices(*skeleton, skeleton->GetRestPose(), model);
	for (size_t index = 0; index < joints.size(); ++index)
	{
		CHECK(NearlyEqual(model[index] * joints[index].InverseBind, glm::mat4(1.0f), 1e-5f));
	}
	CHECK(NearlyEqual(glm::vec3(model[*skeleton->FindJoint("Hand.L")][3]), glm::vec3(0.74f, 1.45f, 0.0f), 1e-5f));

	const Ref<MeshSource> body = project.Sub<MeshSource>("Mesh/Body");
	REQUIRE(body != nullptr);
	const MeshData& data = body->GetData();
	REQUIRE(data.Skin.has_value());
	CHECK(data.Skin->Skeleton == skeleton->GetHandle());
	REQUIRE(data.Skin->InverseBind.size() == 21);
	REQUIRE(data.Joints.size() == data.Positions.size());
	const uint32_t hand = *skeleton->FindJoint("Hand.L");
	bool blended = false;
	for (size_t vertex = 0; vertex < data.Positions.size(); ++vertex)
	{
		const glm::vec4 weights = data.Weights[vertex];
		CHECK(weights.x + weights.y + weights.z + weights.w == doctest::Approx(1.0f));
		// The vertices at the tip of the left hand (x = 0.86) follow the hand alone: the skin's indices were remapped.
		if (data.Positions[vertex].x > 0.855f)
		{
			CHECK(data.Joints[vertex].x == hand);
			CHECK(weights.x == 1.0f);
		}
		blended = blended || weights.y > 0.0f;
	}
	CHECK(blended);
	// The box of the hand's vertices: from the wrist to the tip.
	const AABB& box = data.Skin->JointBounds[hand];
	CHECK(box.Min.x == doctest::Approx(0.74f));
	CHECK(box.Max.x == doctest::Approx(0.86f));
	CHECK(body->GetDependencies().size() == 3); // two materials and the skeleton
}

TEST_CASE("Animation: the test rig's clips, events and layout")
{
	RigProject project;
	const Model& rig = *project.Rig;
	const Ref<Skeleton> skeleton = project.Sub<Skeleton>("Skeleton/Humanoid");

	const Ref<AnimationClip> walk = project.Sub<AnimationClip>("AnimationClip/walk");
	REQUIRE(walk != nullptr);
	CHECK(walk->GetName() == "walk");
	CHECK(walk->GetDuration() == 1.0);
	CHECK(walk->GetProblems().empty());
	REQUIRE(walk->GetEvents().size() == 2);
	CHECK(walk->GetEvents()[0].Name == "FootstepL");
	CHECK(walk->GetEvents()[0].Time == 0.25);
	CHECK(walk->GetEvents()[1].Name == "FootstepR");
	const AnimationTrack* hips = FindTrack(*walk, "Hips");
	REQUIRE(hips != nullptr);
	CHECK(hips->Skeleton == skeleton->GetHandle());
	REQUIRE(hips->Translation.has_value());
	CHECK(hips->Translation->Times.size() == 17);
	CHECK_FALSE(hips->Rotation.has_value());

	// An event from the sidecar file, rotations stored as normalized shorts.
	const Ref<AnimationClip> wave = project.Sub<AnimationClip>("AnimationClip/wave");
	REQUIRE(wave != nullptr);
	REQUIRE(wave->GetEvents().size() == 1);
	CHECK(wave->GetEvents()[0].Name == "WavePeak");
	CHECK(wave->GetEvents()[0].Time == 0.5);
	CHECK(wave->GetTracks().size() == 3);
	const AnimationTrack* arm = FindTrack(*wave, "UpperArm.R");
	REQUIRE(arm != nullptr);
	const glm::quat sampled = arm->Rotation->SampleRotation(0.3);
	CHECK(
		std::abs(glm::dot(sampled, glm::angleAxis(glm::radians(-30.0f), glm::vec3(0.0f, 0.0f, 1.0f))))
		== doctest::Approx(1.0f).epsilon(1e-6));

	const Ref<AnimationClip> idle = project.Sub<AnimationClip>("AnimationClip/idle");
	REQUIRE(idle != nullptr);
	CHECK(idle->GetDuration() == 2.0);
	CHECK(FindTrack(*idle, "Chest")->Rotation->Mode == Interpolation::CubicSpline);
	const auto spinner =
		std::ranges::find_if(idle->GetTracks(), [](const AnimationTrack& track) { return !track.IsJoint(); });
	REQUIRE(spinner != idle->GetTracks().end());
	CHECK(spinner->Path == std::vector<std::string>{ "Spinner" });

	// The entities: joints are none; the armature has the animator, the torch hangs at a holder of the right hand.
	REQUIRE(rig.GetAnimators().size() == 1);
	const ModelAnimator& animator = rig.GetAnimators()[0];
	CHECK(animator.Skeleton == skeleton->GetHandle());
	CHECK(animator.Clips.size() == 5);
	std::vector<std::string> names;
	for (const ModelNode& node : rig.GetNodes())
	{
		names.push_back(node.Name);
	}
	CHECK(names == std::vector<std::string>{ "Armature", "Hand.R", "Torch", "Body", "Spinner" });
	CHECK(animator.Node == 0);
	CHECK(rig.GetNodes()[3].Skin == 0);
	CHECK(rig.GetNodes()[1].AttachJoint == "Hand.R");
	CHECK(rig.GetNodes()[2].Parent == 1);
	CHECK(NearlyEqual(glm::vec3(rig.GetNodes()[2].ModelTransform[3]), glm::vec3(-0.84f, 1.45f, 0.0f), 1e-5f));

	TypeRegistry& types = project.Types.Registry;
	World world(types);
	const Result<Entity> root = ModelUtils::Instantiate(world, rig);
	REQUIRE(root.HasValue());
	const Entity armature = world.FindEntityByName("Armature");
	REQUIRE(armature.HasComponent<AnimatorComponent>());
	const AnimatorComponent& component = armature.GetComponent<AnimatorComponent>();
	CHECK(component.Skeleton == skeleton->GetHandle());
	CHECK(component.Clips == animator.Clips);
	REQUIRE(component.Layers.size() == 1);
	CHECK(component.Layers[0].Name == "Base");
	CHECK(world.FindEntityByName("Body").GetComponent<SkinnedMeshComponent>().Animator == armature.GetUUID());
	const Entity holder = world.FindEntityByName("Hand.R");
	CHECK(holder.GetComponent<BoneAttachmentComponent>().Animator == armature.GetUUID());
	CHECK(holder.GetComponent<BoneAttachmentComponent>().Joint == "Hand.R");
	CHECK(world.GetEntityCount() == 6);

	// Handles stay over a re-import.
	const std::vector<SubAssetRef> before = rig.GetSubAssets();
	REQUIRE(project.Assets.ReloadAsset(project.Assets.GetHandle(RigPath)).HasValue());
	const Ref<Model> again = project.Assets.GetAsset<Model>(project.Assets.GetHandle(RigPath));
	REQUIRE(again->GetSubAssets().size() == before.size());
	for (size_t index = 0; index < before.size(); ++index)
	{
		CHECK(again->GetSubAssets()[index].Handle == before[index].Handle);
	}
}

TEST_CASE("Animation: influences are reduced to the four largest and normalized")
{
	RendererProject project;
	SkinnedTriangle triangle;
	// Eight joints in a chain; the first vertex has eight influences, one joint among them twice.
	Json& nodes = triangle.Gltf.Document["nodes"];
	nodes = Json::parse(R"([ { "name": "Body", "mesh": 0, "skin": 0 } ])");
	Json joints = Json::array();
	for (int index = 1; index <= 8; ++index)
	{
		Json node{ { "name", "J" + std::to_string(index) } };
		if (index < 8)
		{
			node["children"] = Json::array({ index + 1 });
		}
		nodes.push_back(node);
		joints.push_back(index);
	}
	triangle.Gltf.Document["skins"][0]["joints"] = joints;
	triangle.Gltf.Document["scenes"][0]["nodes"] = Json::array({ 0, 1 });
	const int firstJoints =
		triangle.Gltf.Accessor<uint16_t>({ 0, 1, 2, 3, 0, 0, 0, 0, 0, 0, 0, 0 }, GltfBuilder::UnsignedShort, "VEC4");
	const int secondJoints =
		triangle.Gltf.Accessor<uint16_t>({ 4, 5, 6, 1, 0, 0, 0, 0, 0, 0, 0, 0 }, GltfBuilder::UnsignedShort, "VEC4");
	// Unsigned shorts that do not sum to 65535.
	const int firstWeights = triangle.Gltf.Accessor<uint16_t>(
		{ 1000, 6000, 2000, 3000, 100, 0, 0, 0, 0, 0, 0, 0 }, GltfBuilder::UnsignedShort, "VEC4", true);
	const int secondWeights = triangle.Gltf.Accessor<uint16_t>(
		{ 5000, 4000, 500, 1000, 0, 0, 0, 0, 0, 0, 0, 0 }, GltfBuilder::UnsignedShort, "VEC4", true);
	Json& attributes = triangle.Gltf.Document["meshes"][0]["primitives"][0]["attributes"];
	attributes["JOINTS_0"] = firstJoints;
	attributes["WEIGHTS_0"] = firstWeights;
	attributes["JOINTS_1"] = secondJoints;
	attributes["WEIGHTS_1"] = secondWeights;

	const ScopedLogCapture log;
	const Ref<Model> model = LoadDocument(project, triangle.Gltf);
	REQUIRE(model != nullptr);
	const Ref<MeshSource> mesh = FirstSubAsset<MeshSource>(project, *model);
	REQUIRE(mesh != nullptr);
	// Sums: joint 1: 7000, joint 4: 5000, joint 5: 4000, joint 3: 3000; 2, 0 and 6 are dropped.
	CHECK(mesh->GetData().Joints[0] == glm::u16vec4(1, 4, 5, 3));
	const glm::vec4 expected = glm::vec4(7000.0f, 5000.0f, 4000.0f, 3000.0f) / 19000.0f;
	CHECK(NearlyEqual(mesh->GetData().Weights[0], expected, 1e-6f));
	CHECK(mesh->GetData().Weights[1] == glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
	// A vertex without weights follows the first joint of the skin.
	CHECK(mesh->GetData().Weights[2] == glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
	CHECK(log.Contains(LogLevel::Warn, "only the four largest joint influences"));
	CHECK(log.Contains(LogLevel::Warn, "vertices without skin weights"));
}

TEST_CASE("Animation: joints with parents outside the skin, and roots that are not first")
{
	RendererProject project;
	SkinnedTriangle triangle;
	// Armature > A > Between > B, with the skin listing only B and A (the child first) and no inverse bind matrices.
	triangle.Gltf.Document["nodes"] = Json::parse(R"([
		{ "name": "Scene root", "children": [ 1, 5 ] },
		{ "name": "Armature", "scale": [ 0.01, 0.01, 0.01 ], "children": [ 2 ] },
		{ "name": "A", "translation": [ 0, 100, 0 ], "children": [ 3 ] },
		{ "name": "Between", "translation": [ 100, 0, 0 ], "children": [ 4 ] },
		{ "name": "B", "translation": [ 0, 100, 0 ] },
		{ "name": "Body", "mesh": 0, "skin": 0, "translation": [ 7, 7, 7 ] } ])");
	triangle.Gltf.Document["skins"][0]["joints"] = Json::array({ 4, 2 });
	const Ref<Model> model = LoadDocument(project, triangle.Gltf);
	REQUIRE(model != nullptr);
	const Ref<Skeleton> skeleton = FirstSubAsset<Skeleton>(project, *model);
	REQUIRE(skeleton != nullptr);
	REQUIRE(skeleton->GetJointCount() == 3);
	CHECK(skeleton->GetJoints()[0].Name == "A");
	CHECK(skeleton->GetJoints()[1].Name == "Between");
	CHECK(skeleton->GetJoints()[2].Name == "B");
	CHECK(skeleton->GetJoints()[1].Parent == 0);
	CHECK(skeleton->GetJoints()[2].Parent == 1);
	CHECK(skeleton->GetJoints()[2].InverseBind == glm::mat4(1.0f));
	// The animator is at the armature, whose scale stays the entity's.
	REQUIRE(model->GetAnimators().size() == 1);
	CHECK(model->GetNodes()[static_cast<size_t>(model->GetAnimators()[0].Node)].Name == "Armature");
	// The skin's first joint (B) is skeleton joint 2.
	const Ref<MeshSource> mesh = FirstSubAsset<MeshSource>(project, *model);
	CHECK(mesh->GetData().Joints[0].x == 2);
	CHECK(mesh->GetData().Joints[1].x == 0);
}

TEST_CASE("Animation: skins that share joints make one skeleton, and a mesh may be skinned and rigid")
{
	RendererProject project;
	SkinnedTriangle triangle;
	const int shifted =
		triangle.Gltf.Accessor<float>({ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, 0, 0, 1 }, GltfBuilder::Float, "MAT4");
	triangle.Gltf.Document["skins"].push_back(Json{ { "joints", { 2 } }, { "inverseBindMatrices", shifted } });
	// The second skin has one joint: its vertices may only name joint 0, so it draws another mesh.
	triangle.Gltf.Document["meshes"].push_back(triangle.Gltf.Document["meshes"][0]);
	triangle.Gltf.Document["meshes"][1]["name"] = "Other";
	const int zeros =
		triangle.Gltf.Accessor<uint8_t>({ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, GltfBuilder::UnsignedByte, "VEC4");
	triangle.Gltf.Document["meshes"][1]["primitives"][0]["attributes"]["JOINTS_0"] = zeros;
	Json& nodes = triangle.Gltf.Document["nodes"];
	nodes[0]["children"] = Json::array({ 1, 3, 4, 5 });
	nodes.push_back(Json{ { "name", "Second" }, { "mesh", 1 }, { "skin", 1 } });
	nodes.push_back(Json{ { "name", "Rigid" }, { "mesh", 0 } });
	const Ref<Model> model = LoadDocument(project, triangle.Gltf);
	REQUIRE(model != nullptr);
	CHECK(model->GetSubAssetHandles(AssetType::Skeleton).size() == 1);
	CHECK(model->GetAnimators().size() == 1);
	const std::vector<AssetHandle> meshes = model->GetSubAssetHandles(AssetType::Mesh);
	REQUIRE(meshes.size() == 2);
	const Ref<MeshSource> other = project.Assets.GetAsset<MeshSource>(meshes[1]);
	// Each mesh is bound with the matrices of its own skin, for the same joint.
	CHECK(other->GetData().Joints[0].x == 1);
	CHECK(other->GetData().Skin->InverseBind[1][3].x == 5.0f);
	CHECK(project.Assets.GetAsset<MeshSource>(meshes[0])->GetData().Skin->InverseBind[1][3].x == 0.0f);
	const auto node = [&](std::string_view name) {
		return *std::ranges::find(model->GetNodes(), name, &ModelNode::Name);
	};
	CHECK(node("Rigid").Mesh == meshes[0]);
	CHECK(node("Rigid").Skin == -1);
	CHECK(node("Body").Skin == 0);
	CHECK(node("Second").Skin == 0);
}

TEST_CASE("Animation: a clip's keys are ordered, and what cannot be used is reported")
{
	RendererProject project;
	SkinnedTriangle triangle;
	GltfBuilder& gltf = triangle.Gltf;
	const int unsorted = gltf.Accessor<float>({ 1.0f, 0.5f, 1.0f, 0.75f }, GltfBuilder::Float, "SCALAR");
	const int values = gltf.Accessor<float>({ 1, 0, 0, 2, 0, 0, 3, 0, 0, 4, 0, 0 }, GltfBuilder::Float, "VEC3");
	const int negative = gltf.Accessor<float>({ -1.0f, 0.0f }, GltfBuilder::Float, "SCALAR");
	const int two = gltf.Accessor<float>({ 0, 0, 0, 1, 1, 1 }, GltfBuilder::Float, "VEC3");
	const int zeroLength = gltf.Accessor<float>({ 0, 0, 0, 0 }, GltfBuilder::Float, "VEC4");
	const int one = gltf.Accessor<float>({ 0.0f }, GltfBuilder::Float, "SCALAR");
	Json animation;
	animation["name"] = "odd";
	animation["samplers"] = Json::array({ Json{ { "input", unsorted }, { "output", values } },
	                                      Json{ { "input", negative }, { "output", two } },
	                                      Json{ { "input", one }, { "output", zeroLength } } });
	animation["channels"] =
		Json::array({ Json{ { "sampler", 0 }, { "target", { { "node", 1 }, { "path", "translation" } } } },
	                  Json{ { "sampler", 1 }, { "target", { { "node", 2 }, { "path", "scale" } } } },
	                  Json{ { "sampler", 2 }, { "target", { { "node", 2 }, { "path", "rotation" } } } } });
	animation["extras"] = Json::parse(R"({ "Events": [ { "Time": "early", "Name": "x" } ] })");
	gltf.Document["animations"] = Json::array({ animation });
	project.Directory.WriteFile("Assets/T.ganim", R"({ "Clips": { "missing": { "Events": [] } } })");

	const Ref<Model> model = LoadDocument(project, gltf);
	REQUIRE(model != nullptr);
	const Ref<AnimationClip> clip = FirstSubAsset<AnimationClip>(project, *model);
	REQUIRE(clip != nullptr);
	// Keys 0.5 -> (2,0,0), 0.75 -> (4,0,0), 1.0 -> the later of the two keys at 1.0, (3,0,0).
	REQUIRE(FindTrack(*clip, "A") != nullptr);
	const AnimationCurve& curve = *FindTrack(*clip, "A")->Translation;
	CHECK(curve.Times == std::vector<float>{ 0.5f, 0.75f, 1.0f });
	CHECK(curve.Values == std::vector<float>{ 2, 0, 0, 4, 0, 0, 3, 0, 0 });
	CHECK(FindTrack(*clip, "B") == nullptr);
	CHECK(clip->GetEvents().empty());
	CHECK(Contains(clip->GetProblems(), "has a key before time 0"));
	CHECK(Contains(clip->GetProblems(), "a rotation of no length"));
	CHECK(Contains(clip->GetProblems(), "its events are not read"));
	CHECK(Contains(clip->GetProblems(), "names a clip 'missing'"));
}

TEST_CASE("Animation: a clip that moves a node with a sibling of the same name says so")
{
	// Two wheels beside each other, and a hub below each: entities, so the clips find them by their path.
	const auto problemsOf = [](int node, const char* secondName) {
		RendererProject project;
		SkinnedTriangle triangle;
		GltfBuilder& gltf = triangle.Gltf;
		Json& nodes = gltf.Document["nodes"];
		const auto first = static_cast<int>(nodes.size());
		nodes.push_back(Json{ { "name", "Wheel" }, { "children", { first + 2 } } });
		nodes.push_back(Json{ { "name", secondName }, { "children", { first + 3 } } });
		nodes.push_back(Json{ { "name", "Hub" } });
		nodes.push_back(Json{ { "name", "Hub" } });
		nodes.push_back(Json{ { "name", "Car" }, { "children", { first, first + 1 } } });
		gltf.Document["scenes"][0]["nodes"].push_back(first + 4);
		const int time = gltf.Accessor<float>({ 0.0f, 1.0f }, GltfBuilder::Float, "SCALAR");
		const int value = gltf.Accessor<float>({ 0, 0, 0, 1, 0, 0 }, GltfBuilder::Float, "VEC3");
		Json animation{ { "name", "roll" } };
		animation["samplers"] = Json::array({ Json{ { "input", time }, { "output", value } } });
		animation["channels"] = Json::array(
			{ Json{ { "sampler", 0 }, { "target", { { "node", first + node }, { "path", "translation" } } } } });
		gltf.Document["animations"] = Json::array({ animation });
		const Ref<Model> model = LoadDocument(project, gltf);
		REQUIRE(model != nullptr);
		const Ref<AnimationClip> clip = FirstSubAsset<AnimationClip>(project, *model);
		REQUIRE(clip != nullptr);
		return clip->GetProblems();
	};
	constexpr std::string_view Expected = "have the same name; the clip moves the first";
	CHECK(problemsOf(0, "Wheel").empty()); // the first is the one that moves
	CHECK(problemsOf(2, "Wheel").empty());
	CHECK(Contains(problemsOf(1, "Wheel"), Expected));
	CHECK(Contains(problemsOf(3, "Wheel"), Expected)); // the hub is unique, the wheel above it is not
	CHECK(problemsOf(1, "Wheel 2").empty());
	CHECK(problemsOf(3, "Wheel 2").empty());
}

TEST_CASE("Animation: corrupt skins and clips fail the import with a reason")
{
	const auto fails = [](auto&& corrupt, std::string_view reason) {
		RendererProject project;
		SkinnedTriangle triangle;
		corrupt(triangle);
		project.Directory.WriteFile("Assets/T.gltf", triangle.Gltf.Text());
		project.Assets.Scan();
		const ScopedLogCapture log;
		const Result<Ref<Asset>> loaded = project.Assets.LoadAsset(project.Assets.GetHandle("Assets/T.gltf"));
		REQUIRE_FALSE(loaded.HasValue());
		CHECK_MESSAGE(loaded.GetError().Message.find(reason) != std::string::npos, loaded.GetError().Message);
	};
	constexpr float Nan = std::numeric_limits<float>::quiet_NaN();
	fails(
		[&](SkinnedTriangle& t) {
			t.Gltf.Document["meshes"][0]["primitives"][0]["attributes"]["WEIGHTS_0"] =
				t.Gltf.Accessor<float>({ Nan, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 }, GltfBuilder::Float, "VEC4");
		},
		"a skin weight is negative or not finite");
	fails(
		[&](SkinnedTriangle& t) {
			t.Gltf.Document["meshes"][0]["primitives"][0]["attributes"]["WEIGHTS_0"] =
				t.Gltf.Accessor<float>({ -1, 2, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 }, GltfBuilder::Float, "VEC4");
		},
		"a skin weight is negative or not finite");
	fails(
		[&](SkinnedTriangle& t) {
			t.Gltf.Document["meshes"][0]["primitives"][0]["attributes"]["JOINTS_0"] =
				t.Gltf.Accessor<uint8_t>({ 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, GltfBuilder::UnsignedByte, "VEC4");
		},
		"a vertex refers to joint 2 of a skin with 2");
	fails(
		[&](SkinnedTriangle& t) {
			std::vector<float> matrices(32, 0.0f);
			matrices[5] = Nan;
			t.Gltf.Document["skins"][0]["inverseBindMatrices"] =
				t.Gltf.Accessor<float>(matrices, GltfBuilder::Float, "MAT4");
		},
		"not finite");
	fails(
		[&](SkinnedTriangle& t) {
			const int time = t.Gltf.Accessor<float>({ 0.0f }, GltfBuilder::Float, "SCALAR");
			const int value = t.Gltf.Accessor<float>({ Nan, 0, 0 }, GltfBuilder::Float, "VEC3");
			t.Gltf.Document["animations"] = Json::array(
				{ Json{ { "samplers", { { { "input", time }, { "output", value } } } },
		                { "channels",
		                  { { { "sampler", 0 }, { "target", { { "node", 1 }, { "path", "translation" } } } } } } } });
		},
		"not finite");
}

TEST_CASE("Animation: a skeleton with too many joints is left out with a warning")
{
	RendererProject project;
	SkinnedTriangle triangle;
	Json& nodes = triangle.Gltf.Document["nodes"];
	nodes = Json::parse(R"([ { "name": "Body", "mesh": 0, "skin": 0 }, { "name": "Root", "children": [] } ])");
	Json joints = Json::array();
	for (int index = 0; index < 1025; ++index)
	{
		nodes[1]["children"].push_back(index + 2);
		nodes.push_back(Json::object());
		joints.push_back(index + 2);
	}
	triangle.Gltf.Document["skins"][0]["joints"] = joints;
	triangle.Gltf.Document["scenes"][0]["nodes"] = Json::array({ 0, 1 });
	const ScopedLogCapture log;
	const Ref<Model> model = LoadDocument(project, triangle.Gltf);
	REQUIRE(model != nullptr);
	CHECK(model->GetSubAssetHandles(AssetType::Skeleton).empty());
	CHECK(model->GetAnimators().empty());
	CHECK(log.Contains(LogLevel::Warn, "more than 1024"));
	CHECK_FALSE(FirstSubAsset<MeshSource>(project, *model)->GetData().Skin.has_value());
}
