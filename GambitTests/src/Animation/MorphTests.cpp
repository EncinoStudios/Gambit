#include <doctest/doctest.h>

#include "Animation/AnimationTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Animation/AnimationWorld.h"
#include "Gambit/Animation/Tween.h"
#include "Gambit/Renderer/Components/RenderComponents.h"
#include "Gambit/Renderer/MeshSource.h"
#include "Gambit/Renderer/MeshUtils.h"
#include "Gambit/Renderer/Systems/RenderExtractionSystem.h"

#include <algorithm>
#include <cmath>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// The morph model (tools/gen_test_gltf.py) instantiated in a world with the animation running.
	struct MorphScene
	{
		RendererProject Project;
		Scope<World> Scene;
		Ref<Model> Source;
		Entity Face;
		Entity Twin;
		Entity Pillar;

		MorphScene()
		{
			Project.CopyTestAsset("Models/Morph.glb", "Assets/Morph.glb");
			Project.Assets.Scan();
			Source = Project.Assets.GetAsset<Model>(Project.Assets.GetHandle("Assets/Morph.glb"));
			REQUIRE(Source != nullptr);
			Scene = CreateScope<World>(Project.Types.Registry);
			REQUIRE(ModelUtils::Instantiate(*Scene, *Source).HasValue());
			Face = Scene->FindEntityByName("Face");
			Twin = Scene->FindEntityByName("Twin");
			Pillar = Scene->FindEntityByName("Pillar");
			REQUIRE(Scene->GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
			REQUIRE(AttachAnimation(*Scene, { &Project.Assets }).HasValue());
		}

		[[nodiscard]] Ref<MeshSource> Mesh(Entity entity)
		{
			return Project.Assets.GetAsset<MeshSource>(entity.GetComponent<MeshRendererComponent>().Mesh);
		}

		[[nodiscard]] UUID Clip(std::string_view name)
		{
			const AssetHandle model = Project.Assets.GetHandle("Assets/Morph.glb");
			for (const AssetRecord& record : Project.Assets.GetRegistry().ListSubAssets(model))
			{
				if (record.SubAssetKey == "AnimationClip/" + std::string(name))
				{
					return record.Handle;
				}
			}
			FAIL("no clip ", std::string(name));
			return {};
		}

		// The entity whose animator plays the clip.
		[[nodiscard]] Entity AnimatorOf(std::string_view clip)
		{
			const UUID handle = Clip(clip);
			for (const entt::entity entity : Scene->View<AnimatorComponent>())
			{
				const Entity candidate(entity, Scene.get());
				const std::vector<UUID>& clips = candidate.GetComponent<AnimatorComponent>().Clips;
				if (std::ranges::find(clips, handle) != clips.end())
				{
					return candidate;
				}
			}
			FAIL("no animator of ", std::string(clip));
			return {};
		}

		void Play(std::string_view clip, const PlayOptions& options = {})
		{
			REQUIRE(PlayClip(*Scene, AnimatorOf(clip), Clip(clip), options).HasValue());
		}

		void Step(int ticks = 1, float seconds = 0.25f, SimulationMode mode = SimulationMode::Play)
		{
			for (int tick = 0; tick < ticks; ++tick)
			{
				Scene->Tick(TimeStep(seconds), mode);
			}
		}

		[[nodiscard]] static std::vector<float> Weights(Entity entity)
		{
			return entity.GetComponent<MorphWeightsComponent>().Weights;
		}

		[[nodiscard]] std::vector<std::string> Problems()
		{
			const std::span<const std::string> problems = AnimationWorld::Find(*Scene)->GetProblems();
			return { problems.begin(), problems.end() };
		}
	};

	void CheckWeights(const std::vector<float>& weights, const std::vector<float>& expected, float epsilon = 1e-5f)
	{
		REQUIRE(weights.size() == expected.size());
		for (size_t index = 0; index < weights.size(); ++index)
		{
			CHECK_MESSAGE(std::abs(weights[index] - expected[index]) <= epsilon, index, ": ", weights[index]);
		}
	}

	const MorphTarget& Target(const MeshSource& mesh, std::string_view name)
	{
		const std::optional<uint32_t> index = mesh.FindMorph(name);
		REQUIRE_MESSAGE(index.has_value(), std::string(name));
		return mesh.GetMorphs()[*index];
	}

	// A quad with the given targets (each a list of attributes) and, if asked, normals.
	struct Quad
	{
		GltfBuilder Gltf;

		explicit Quad(bool normals = true)
		{
			const int positions =
				Gltf.Accessor<float>({ 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0 }, GltfBuilder::Float, "VEC3");
			const int indices = Gltf.Accessor<uint16_t>({ 0, 1, 2, 0, 2, 3 }, GltfBuilder::UnsignedShort, "SCALAR");
			Gltf.Document["meshes"] = Json::parse(R"([ { "primitives": [ { "attributes": {}, "targets": [] } ] } ])");
			Primitive()["attributes"]["POSITION"] = positions;
			if (normals)
			{
				Primitive()["attributes"]["NORMAL"] =
					Gltf.Accessor<float>({ 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1 }, GltfBuilder::Float, "VEC3");
			}
			Primitive()["indices"] = indices;
			Gltf.Document["nodes"] = Json::parse(R"([ { "name": "Quad", "mesh": 0 } ])");
			Gltf.Document["scenes"] = Json::parse(R"([ { "nodes": [ 0 ] } ])");
		}

		[[nodiscard]] Json& Primitive() { return Gltf.Document["meshes"][0]["primitives"][0]; }

		void Target(const Json& attributes) { Primitive()["targets"].push_back(attributes); }

		[[nodiscard]] int Vectors(const std::vector<float>& values)
		{
			return Gltf.Accessor<float>(values, GltfBuilder::Float, "VEC3");
		}

		[[nodiscard]] Result<Ref<Asset>> Load(RendererProject& project)
		{
			project.Directory.WriteFile("Assets/Q.gltf", Gltf.Text());
			project.Assets.Scan();
			return project.Assets.LoadAsset(project.Assets.GetHandle("Assets/Q.gltf"));
		}

		[[nodiscard]] Ref<MeshSource> Mesh(RendererProject& project)
		{
			const Result<Ref<Asset>> model = Load(project);
			REQUIRE_MESSAGE(model.HasValue(), (model.HasValue() ? std::string() : model.GetError().Message));
			const std::vector<AssetHandle> meshes =
				static_cast<const Model&>(**model).GetSubAssetHandles(AssetType::Mesh);
			REQUIRE(meshes.size() == 1);
			return project.Assets.GetAsset<MeshSource>(meshes[0]);
		}
	};
}

TEST_CASE("Animation: morph targets are imported with their names, default weights and only what they move")
{
	MorphScene scene;
	const Ref<MeshSource> face = scene.Mesh(scene.Face);
	REQUIRE(face->GetMorphs().size() == 3);
	CHECK(face->GetMorphs()[0].Name == "Bulge");
	CHECK(face->GetMorphs()[1].Name == "Wide");
	CHECK(face->GetMorphs()[2].Name == "Corner");
	CHECK(face->GetData().MorphWeights == std::vector<float>{ 0.0f, 0.0f, 0.0f });

	// The bulge leaves the border of the square alone, the stretch the middle column; the corner is one quadrant.
	const MorphTarget& bulge = Target(*face, "Bulge");
	CHECK(bulge.Vertices.size() == 49);
	CHECK(bulge.Normals.size() == 49);
	CHECK(Target(*face, "Wide").Vertices.size() == 72);
	CHECK(Target(*face, "Wide").Normals.empty());
	CHECK(Target(*face, "Corner").Vertices.size() == 9);
	CHECK(NearlyEqual(bulge.Bounds.Min, glm::vec3(0.0f)));
	CHECK(NearlyEqual(bulge.Bounds.Max, glm::vec3(0.0f, 0.0f, 0.3f)));

	// Each node starts with its own weights or those of the mesh.
	CheckWeights(MorphScene::Weights(scene.Face), { 0.0f, 0.0f, 0.0f });
	CheckWeights(MorphScene::Weights(scene.Twin), { 1.0f, 0.0f, 0.0f });
	const Ref<MeshSource> pillar = scene.Mesh(scene.Pillar);
	REQUIRE(pillar->GetMorphs().size() == 1);
	CHECK(pillar->GetData().Skin.has_value());
	CHECK(pillar->GetMorphs()[0].Name == "Swell");
}

TEST_CASE("Animation: sparse morph accessors give what dense ones give")
{
	const std::vector<float> dense{ 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 3, 0 };
	RendererProject project;
	Quad first;
	first.Target(Json{ { "POSITION", first.Vectors(dense) } });
	const Ref<MeshSource> expected = first.Mesh(project);

	RendererProject other;
	Quad second;
	// The same as zeros with two sparse values, their indices out of order.
	const int indices = second.Gltf.Accessor<uint16_t>({ 3, 1 }, GltfBuilder::UnsignedShort, "SCALAR");
	const int values = second.Gltf.Accessor<float>({ 0, 3, 0, 0, 0, 2 }, GltfBuilder::Float, "VEC3");
	const Json& views = second.Gltf.Document["accessors"];
	Json sparse{ { "componentType", GltfBuilder::Float }, { "type", "VEC3" }, { "count", 4 } };
	sparse["sparse"] = { { "count", 2 },
		                 { "indices",
		                   { { "bufferView", views[indices]["bufferView"] },
		                     { "componentType", GltfBuilder::UnsignedShort } } },
		                 { "values", { { "bufferView", views[values]["bufferView"] } } } };
	second.Gltf.Document["accessors"].push_back(sparse);
	second.Target(Json{ { "POSITION", second.Gltf.Document["accessors"].size() - 1 } });
	const Ref<MeshSource> actual = second.Mesh(other);

	const MorphTarget& a = expected->GetMorphs().at(0);
	const MorphTarget& b = actual->GetMorphs().at(0);
	CHECK(a.Name == "Target #0");
	CHECK(a.Vertices.size() == 2);
	CHECK(a.Vertices == b.Vertices);
	CHECK(a.Positions == b.Positions);
	CHECK(a.Bounds == b.Bounds);
}

TEST_CASE("Animation: morph targets follow the vertices that flat normals and tangents split")
{
	RendererProject project;
	Quad quad(false);
	// Without normals every corner becomes a vertex of its own, and the file's normal deltas mean nothing.
	quad.Target(Json{ { "POSITION", quad.Vectors({ 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0 }) },
	                  { "NORMAL", quad.Vectors({ 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0 }) } });
	const Ref<MeshSource> mesh = quad.Mesh(project);
	const MeshData& data = mesh->GetData();
	const MorphTarget& target = data.Morphs.at(0);
	CHECK(target.Normals.empty());
	// Vertex 0 of the file is a corner of both triangles: both of its copies move.
	REQUIRE(data.GetVertexCount() == 6);
	REQUIRE(target.Vertices.size() == 2);
	for (size_t entry = 0; entry < target.Vertices.size(); ++entry)
	{
		CHECK(data.Positions[target.Vertices[entry]] == glm::vec3(0.0f));
		CHECK(target.Positions[entry] == glm::vec3(0.0f, 0.0f, 1.0f));
	}
}

TEST_CASE("Animation: morph targets that cannot be are errors of the import")
{
	const auto fails = [](Quad& quad, std::string_view what) {
		RendererProject project;
		const Result<Ref<Asset>> model = quad.Load(project);
		REQUIRE_FALSE(model.HasValue());
		CHECK_MESSAGE(model.GetError().Message.find(what) != std::string::npos, model.GetError().Message);
	};
	{
		Quad quad;
		quad.Target(Json{ { "POSITION", quad.Vectors({ 0, 0, 1 }) } });
		fails(quad, "glTF");
	}
	{
		Quad quad;
		const float nan = std::numeric_limits<float>::quiet_NaN();
		quad.Target(Json{ { "POSITION", quad.Vectors({ nan, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }) } });
		fails(quad, "not finite");
	}
	{
		// The same accessor again and again is fine as long as it is little (HostileRigTests has the rest).
		Quad quad;
		const int positions = quad.Vectors({ 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1 });
		quad.Gltf.Document["accessors"][positions] = Json{
			{ "componentType", GltfBuilder::Float }, { "type", "VEC3" }, { "count", 4 }, { "bufferView", positions }
		};
		for (int index = 0; index < 4; ++index)
		{
			quad.Target(Json{ { "POSITION", positions } });
		}
		RendererProject project;
		CHECK(quad.Load(project).HasValue());
	}
}

TEST_CASE("Animation: clips move morph weights, and the weights go back when they let go")
{
	MorphScene scene;
	scene.Play("smile");
	scene.Step(1);
	CheckWeights(MorphScene::Weights(scene.Face), { 0.5f, 0.0f, 0.25f });
	// The other entity with the same mesh keeps its own.
	CheckWeights(MorphScene::Weights(scene.Twin), { 1.0f, 0.0f, 0.0f });
	scene.Step(1);
	CheckWeights(MorphScene::Weights(scene.Face), { 1.0f, 0.0f, 0.5f });

	Entity animator = scene.AnimatorOf("smile");
	REQUIRE(StopLayer(*scene.Scene, animator, 0, 0.0f).HasValue());
	scene.Step(1);
	CheckWeights(MorphScene::Weights(scene.Face), { 0.0f, 0.0f, 0.0f });
	// Given back: gameplay writes them again.
	scene.Face.GetComponent<MorphWeightsComponent>().Weights = { 0.0f, 0.75f, 0.0f };
	scene.Step(1);
	CheckWeights(MorphScene::Weights(scene.Face), { 0.0f, 0.75f, 0.0f });
	CHECK(scene.Problems().empty());
}

TEST_CASE("Animation: morph weights blend by the weight of a layer and across a crossfade")
{
	MorphScene scene;
	scene.Face.GetComponent<MorphWeightsComponent>().Weights = { 0.0f, 1.0f, 0.0f };
	scene.Play("smile");
	Entity animator = scene.AnimatorOf("smile");
	AnimationLayer& layer = animator.GetComponent<AnimatorComponent>().Layers.at(0);
	layer.Weight = 0.5f;
	scene.Step(2);
	// Half way between what gameplay had and the clip's [1, 0, 0.5].
	CheckWeights(MorphScene::Weights(scene.Face), { 0.5f, 0.5f, 0.25f });

	layer.Weight = 1.0f;
	layer.Playing = true;
	// jump holds [0, 0, 0] before half a second: half way through the fade the face is half way there.
	PlayOptions options;
	options.Fade = 0.5f;
	scene.Play("jump", options);
	scene.Step(1);
	CheckWeights(MorphScene::Weights(scene.Face), { 0.25f, 0.0f, 0.125f });
}

TEST_CASE("Animation: additive layers add what their clip changes of the morph weights")
{
	MorphScene scene;
	scene.Face.GetComponent<MorphWeightsComponent>().Weights = { 0.25f, 1.0f, 0.0f };
	Entity animator = scene.AnimatorOf("smile");
	AnimationLayer& layer = animator.GetComponent<AnimatorComponent>().Layers.at(0);
	layer.BlendMode = AnimationBlendMode::Additive;
	scene.Play("smile");
	scene.Step(1);
	CheckWeights(MorphScene::Weights(scene.Face), { 0.75f, 1.0f, 0.25f });

	// Two layers add up, each what its clip moves: a glTF clip always has curves for all targets of a mesh.
	AnimationLayer second = animator.GetComponent<AnimatorComponent>().Layers.at(0);
	second.Name = "Second";
	second.Weight = 0.5f;
	animator.GetComponent<AnimatorComponent>().Layers.push_back(second);
	scene.Step(1);
	CheckWeights(MorphScene::Weights(scene.Face), { 1.75f, 1.0f, 0.75f });
}

TEST_CASE("Animation: step and cubic weight curves")
{
	MorphScene scene;
	scene.Play("jump");
	scene.Step(1);
	CheckWeights(MorphScene::Weights(scene.Face), { 0.0f, 0.0f, 0.0f });
	scene.Step(1);
	CheckWeights(MorphScene::Weights(scene.Face), { 1.0f, 0.0f, 0.5f });
	scene.Play("ease");
	// Flat tangents: a quarter of the way through the first interval is 0.15625 of the way.
	scene.Step(1, 0.125f);
	CheckWeights(MorphScene::Weights(scene.Face), { 0.15625f, 0.0f, 0.078125f });
}

TEST_CASE("Animation: a clip moves the joints and the morph weights of a skinned mesh")
{
	MorphScene scene;
	Entity animator = scene.AnimatorOf("bend");
	CHECK(animator.GetName() == "Frame");
	scene.Play("bend");
	scene.Step(2);
	CheckWeights(MorphScene::Weights(scene.Pillar), { 1.0f });
	const Result<JointPose> tip = GetJointLocal(*scene.Scene, animator, *FindJoint(*scene.Scene, animator, "Tip"));
	REQUIRE(tip.HasValue());
	CHECK(SameRotation(tip->Rotation, Turned({ 0.0f, 0.0f, 1.0f }, 60.0f)));
	CHECK(scene.Problems().empty());

	// The skinned mesh need not be below its animator: it is found through its SkinnedMesh.
	REQUIRE(scene.Scene->SetParent(scene.Pillar, {}).HasValue());
	scene.Step(1);
	CheckWeights(MorphScene::Weights(scene.Pillar), { 0.5f });
	CHECK(scene.Problems().empty());
}

TEST_CASE("Animation: edit mode and copies of a world with morph weights")
{
	MorphScene scene;
	scene.Play("smile");
	scene.Step(1, 0.25f, SimulationMode::Edit);
	// The authored scene is not changed while editing.
	CheckWeights(MorphScene::Weights(scene.Face), { 0.0f, 0.0f, 0.0f });

	scene.Step(1);
	const Scope<World> copy = World::Copy(*scene.Scene);
	REQUIRE(copy->GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
	REQUIRE(AttachAnimation(*copy, { &scene.Project.Assets }).HasValue());
	scene.Step(1);
	copy->Tick(TimeStep(0.25f), SimulationMode::Play);
	const Entity face = copy->FindEntityByName("Face");
	CheckWeights(face.GetComponent<MorphWeightsComponent>().Weights, { 1.0f, 0.0f, 0.5f });
	CHECK(copy->ComputeStateHash() == scene.Scene->ComputeStateHash());
}

TEST_CASE("Animation: a tween moves a morph weight, and a weight it moves is in the state hash")
{
	MorphScene scene;
	const uint64_t before = scene.Scene->ComputeStateHash();
	TweenTrack track;
	track.Field = "MorphWeights.Weights.2";
	track.To = { 1.0 };
	track.Duration = 0.5f;
	REQUIRE(AddTween(scene.Face, track).HasValue());
	scene.Step(1);
	CheckWeights(MorphScene::Weights(scene.Face), { 0.0f, 0.5f, 0.0f });
	CHECK(scene.Scene->ComputeStateHash() != before);
}

TEST_CASE("Animation: a model reloaded with other morph targets while a clip moves them")
{
	// `count` targets at the weights `defaults`, which the clip moves to 1, 2, 3, ...
	const auto file = [](int count) {
		Quad quad;
		Json names = Json::array();
		std::vector<float> keys(static_cast<size_t>(count), 0.0f);
		for (int target = 0; target < count; ++target)
		{
			quad.Target(Json{ { "POSITION", quad.Vectors(std::vector<float>(12, 1.0f)) } });
			names.push_back(std::format("T{}", target));
			keys.push_back(static_cast<float>(target + 1));
		}
		Json& document = quad.Gltf.Document;
		document["meshes"][0]["extras"] = { { "targetNames", names } };
		document["meshes"][0]["weights"] = std::vector<float>(static_cast<size_t>(count), 0.5f);
		const int times = quad.Gltf.Accessor<float>({ 0, 1 }, GltfBuilder::Float, "SCALAR");
		const int weights = quad.Gltf.Accessor<float>(keys, GltfBuilder::Float, "SCALAR");
		document["animations"] = Json::array(
			{ Json{ { "name", "swell" },
		            { "samplers", Json::array({ Json{ { "input", times }, { "output", weights } } }) },
		            { "channels",
		              Json::array({ Json{ { "sampler", 0 },
		                                  { "target", Json{ { "node", 0 }, { "path", "weights" } } } } }) } } });
		return quad;
	};
	RendererProject project;
	Quad first = file(2);
	const Result<Ref<Asset>> loaded = first.Load(project);
	REQUIRE(loaded.HasValue());
	World world(project.Types.Registry);
	REQUIRE(ModelUtils::Instantiate(world, *std::static_pointer_cast<Model>(*loaded)).HasValue());
	REQUIRE(AttachAnimation(world, { &project.Assets }).HasValue());
	Entity quad = world.FindEntityByName("Quad");
	Entity animator;
	for (const entt::entity entity : world.View<AnimatorComponent>())
	{
		animator = Entity(entity, &world);
	}
	REQUIRE((quad && animator));
	PlayOptions options;
	options.Loop = false;
	const UUID clip = animator.GetComponent<AnimatorComponent>().Clips.at(0);
	REQUIRE(PlayClip(world, animator, clip, options).HasValue());
	const auto step = [&world] { world.Tick(TimeStep(0.5f), SimulationMode::Play); };
	step();
	CheckWeights(MorphScene::Weights(quad), { 0.5f, 1.0f });

	const auto reload = [&project, &file](int count) {
		project.Directory.WriteFile("Assets/Q.gltf", file(count).Gltf.Text());
		REQUIRE(project.Assets.ReloadAsset(project.Assets.GetHandle("Assets/Q.gltf")).HasValue());
	};
	reload(4);
	step();
	step();
	CheckWeights(MorphScene::Weights(quad), { 1.0f, 2.0f, 3.0f, 4.0f });
	reload(1);
	step();
	// Entries beyond the targets of the mesh mean nothing: what is drawn counts.
	const Ref<MeshSource> mesh = project.Assets.GetAsset<MeshSource>(quad.GetComponent<MeshRendererComponent>().Mesh);
	REQUIRE(mesh != nullptr);
	CheckWeights(MeshUtils::ResolveMorphWeights(mesh->GetData().MorphWeights, MorphScene::Weights(quad)), { 1.0f });
	CHECK(AnimationWorld::Find(world)->GetProblems().empty());
}

TEST_CASE("Animation: new morph targets get the mesh's weights when what a clip held goes back")
{
	// Targets with the default weights 0.25, 0.5, ..., which the clip moves to 3.
	const auto file = [](int count) {
		Quad quad;
		Json names = Json::array();
		std::vector<float> defaults;
		for (int target = 0; target < count; ++target)
		{
			quad.Target(Json{ { "POSITION", quad.Vectors(std::vector<float>(12, 1.0f)) } });
			names.push_back(std::format("T{}", target));
			defaults.push_back(0.25f * static_cast<float>(target + 1));
		}
		std::vector<float> keys = defaults;
		keys.insert(keys.end(), static_cast<size_t>(count), 3.0f);
		Json& document = quad.Gltf.Document;
		document["meshes"][0]["extras"] = { { "targetNames", names } };
		document["meshes"][0]["weights"] = defaults;
		const int times = quad.Gltf.Accessor<float>({ 0, 1 }, GltfBuilder::Float, "SCALAR");
		const int weights = quad.Gltf.Accessor<float>(keys, GltfBuilder::Float, "SCALAR");
		document["animations"] = Json::array(
			{ Json{ { "name", "swell" },
		            { "samplers", Json::array({ Json{ { "input", times }, { "output", weights } } }) },
		            { "channels",
		              Json::array({ Json{ { "sampler", 0 },
		                                  { "target", Json{ { "node", 0 }, { "path", "weights" } } } } }) } } });
		return quad;
	};
	RendererProject project;
	Quad first = file(2);
	const Result<Ref<Asset>> loaded = first.Load(project);
	REQUIRE(loaded.HasValue());
	World world(project.Types.Registry);
	REQUIRE(ModelUtils::Instantiate(world, *std::static_pointer_cast<Model>(*loaded)).HasValue());
	REQUIRE(AttachAnimation(world, { &project.Assets }).HasValue());
	Entity quad = world.FindEntityByName("Quad");
	Entity animator;
	for (const entt::entity entity : world.View<AnimatorComponent>())
	{
		animator = Entity(entity, &world);
	}
	REQUIRE((quad && animator));
	quad.GetComponent<MorphWeightsComponent>().Weights = { 0.75f, -1.0f }; // gameplay's, before the clip takes them
	PlayOptions options;
	options.Loop = false;
	REQUIRE(PlayClip(world, animator, animator.GetComponent<AnimatorComponent>().Clips.at(0), options).HasValue());
	const auto step = [&world] { world.Tick(TimeStep(0.5f), SimulationMode::Play); };
	step();
	step();
	CheckWeights(MorphScene::Weights(quad), { 3.0f, 3.0f });

	project.Directory.WriteFile("Assets/Q.gltf", file(4).Gltf.Text());
	REQUIRE(project.Assets.ReloadAsset(project.Assets.GetHandle("Assets/Q.gltf")).HasValue());
	step();
	CheckWeights(MorphScene::Weights(quad), { 3.0f, 3.0f, 3.0f, 3.0f });
	// Half faded out, the new targets are halfway to the mesh's own weights.
	animator.GetComponent<AnimatorComponent>().Layers.at(0).Weight = 0.5f;
	step();
	CheckWeights(MorphScene::Weights(quad), { 1.875f, 1.0f, 1.875f, 2.0f });
	animator.GetComponent<AnimatorComponent>().Layers.at(0).Weight = 0.0f;
	step();
	CheckWeights(MorphScene::Weights(quad), { 0.75f, -1.0f, 0.75f, 1.0f });
}

TEST_CASE("Animation: morph weights resolve against the mesh: missing ones are the defaults, extra ones nothing")
{
	MorphScene scene;
	const Ref<MeshSource> face = scene.Mesh(scene.Face);
	MeshData data = face->GetData();
	data.MorphWeights = { 0.5f, 0.25f, -1.0f };
	CHECK(MeshUtils::ResolveMorphWeights(data.MorphWeights, {}) == data.MorphWeights);
	const std::array<float, 1> one{ 2.0f };
	CHECK(MeshUtils::ResolveMorphWeights(data.MorphWeights, one) == std::vector<float>{ 2.0f, 0.25f, -1.0f });
	const std::array<float, 5> five{ 1.0f, 2.0f, 3.0f, 4.0f, 5.0f };
	CHECK(MeshUtils::ResolveMorphWeights(data.MorphWeights, five) == std::vector<float>{ 1.0f, 2.0f, 3.0f });
	const std::array<float, 3> bad{ std::numeric_limits<float>::quiet_NaN(), 3.0f,
		                            std::numeric_limits<float>::infinity() };
	CHECK(MeshUtils::ResolveMorphWeights(data.MorphWeights, bad) == std::vector<float>{ 0.5f, 3.0f, -1.0f });
}

TEST_CASE("Animation: extraction gives the morph weights of the last two ticks and snaps them")
{
	MorphScene scene;
	REQUIRE(scene.Scene->GetScheduler().AddSystem(CreateScope<RenderExtractionSystem>()).HasValue());
	RenderExtractionSystem& extraction = *RenderExtractionSystem::Find(*scene.Scene);
	const UUID face = scene.Face.GetUUID();
	const RenderScene& render = extraction.GetRenderScene();
	const auto item = [&]() -> const RenderDrawItem& {
		const auto found = std::ranges::find_if(
			render.DrawItems, [&](const RenderDrawItem& candidate) { return candidate.Entity == face; });
		REQUIRE(found != render.DrawItems.end());
		return *found;
	};
	// A new entity has no history.
	scene.Face.GetComponent<MorphWeightsComponent>().Weights = { 0.5f, 0.0f, 0.0f };
	scene.Step();
	CHECK(item().MorphPrevious == item().MorphCurrent);

	scene.Face.GetComponent<MorphWeightsComponent>().Weights = { 1.0f, 0.0f, 0.0f };
	scene.Step();
	CHECK(item().MorphPrevious == std::vector<float>{ 0.5f, 0.0f, 0.0f });
	CHECK(item().MorphCurrent == std::vector<float>{ 1.0f, 0.0f, 0.0f });

	// Snapped where poses are.
	scene.Face.GetComponent<MorphWeightsComponent>().Weights = { 0.25f, 0.0f, 0.0f };
	extraction.Snap(face);
	scene.Step();
	CHECK(item().MorphPrevious == item().MorphCurrent);
	scene.Face.GetComponent<MorphWeightsComponent>().Weights = { 0.75f, 0.0f, 0.0f };
	extraction.ResetHistory();
	scene.Step();
	CHECK(item().MorphPrevious == item().MorphCurrent);

	// Another mesh does not move here from the weights of the last one.
	scene.Face.GetComponent<MorphWeightsComponent>().Weights = { 0.1f };
	scene.Face.GetComponent<MeshRendererComponent>().Mesh = scene.Pillar.GetComponent<MeshRendererComponent>().Mesh;
	scene.Step();
	CHECK(item().MorphPrevious == std::vector<float>{ 0.1f });

	// Without the component the mesh had its own weights, which an empty list stands for.
	scene.Face.RemoveComponent<MorphWeightsComponent>();
	scene.Step();
	scene.Step();
	CHECK(item().MorphCurrent.empty());
	scene.Face.AddComponent<MorphWeightsComponent>().Weights = { 1.0f };
	scene.Step();
	CHECK(item().MorphPrevious.empty());
	CHECK(item().MorphCurrent == std::vector<float>{ 1.0f });
}
