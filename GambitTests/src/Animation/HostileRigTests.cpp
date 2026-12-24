#include <doctest/doctest.h>

#include "Animation/AnimationTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Animation/AnimationClip.h"
#include "Gambit/Animation/Skeleton.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/Random.h"
#include "Gambit/Renderer/MeshSource.h"
#include "Gambit/Renderer/Model.h"
#include "Gambit/Renderer/ModelUtils.h"
#include "Gambit/Renderer/Systems/RenderExtractionSystem.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

// Files and numbers that were written to break the importer and the animation, and a second implementation of how skins
// become skeletons.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	Result<Ref<Asset>> Load(RendererProject& project, std::string_view text, const char* path = "Assets/T.gltf")
	{
		project.Directory.WriteFile(path, text);
		project.Assets.Scan();
		return project.Assets.LoadAsset(project.Assets.GetHandle(path));
	}

	std::string LoadError(const GltfBuilder& document)
	{
		RendererProject project;
		const Result<Ref<Asset>> loaded = Load(project, document.Text());
		return loaded ? std::string() : loaded.GetError().Message;
	}

	// Nodes 0 to `count` - 1, each the child of the one before, in one scene.
	Json MakeChain(size_t count)
	{
		Json nodes = Json::array();
		for (size_t index = 0; index < count; ++index)
		{
			Json node{ { "name", std::format("N{}", index) } };
			if (index + 1 < count)
			{
				node["children"] = Json::array({ index + 1 });
			}
			nodes.push_back(std::move(node));
		}
		return nodes;
	}

	// A triangle whose vertices follow the first joint of its skin.
	void AddSkinnedTriangle(GltfBuilder& document)
	{
		const int positions = document.Accessor<float>({ 0, 0, 0, 1, 0, 0, 0, 1, 0 }, GltfBuilder::Float, "VEC3");
		const int joints =
			document.Accessor<uint8_t>({ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, GltfBuilder::UnsignedByte, "VEC4");
		const int weights =
			document.Accessor<float>({ 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 }, GltfBuilder::Float, "VEC4");
		document.Document["meshes"] = Json::array({ Json{ { "primitives", Json::array({ Json::object() }) } } });
		document.Document["meshes"][0]["primitives"][0]["attributes"] =
			Json{ { "POSITION", positions }, { "JOINTS_0", joints }, { "WEIGHTS_0", weights } };
	}

	// ---- Which skins share a skeleton, straight from D-116: groups merge until none touch ----

	struct Forest
	{
		std::vector<int> Parent; // a parent has a smaller index
		std::set<int> Joints;
		std::set<int> Animated;
	};

	struct PlainGroup
	{
		std::set<int> Joints;
		std::set<int> Closure;
		int Anchor = -1;
	};

	std::vector<int> PathToRoot(const Forest& forest, int node)
	{
		std::vector<int> path;
		for (; node >= 0; node = forest.Parent[static_cast<size_t>(node)])
		{
			path.push_back(node);
		}
		path.push_back(-1);
		return path;
	}

	PlainGroup Close(const Forest& forest, std::set<int> joints)
	{
		PlainGroup group;
		// The lowest node above all joints which is no joint and which no clip moves.
		for (const int candidate : PathToRoot(forest, forest.Parent[static_cast<size_t>(*joints.begin())]))
		{
			const bool above = std::ranges::all_of(joints, [&](int joint) {
				const std::vector<int> path = PathToRoot(forest, forest.Parent[static_cast<size_t>(joint)]);
				return std::ranges::find(path, candidate) != path.end();
			});
			if (above && !forest.Joints.contains(candidate) && !forest.Animated.contains(candidate))
			{
				group.Anchor = candidate;
				break;
			}
		}
		for (const int joint : joints)
		{
			for (int node = joint; node != group.Anchor; node = forest.Parent[static_cast<size_t>(node)])
			{
				group.Closure.insert(node);
			}
		}
		group.Joints = std::move(joints);
		return group;
	}

	std::vector<PlainGroup> GroupPlainly(const Forest& forest, const std::vector<std::set<int>>& skins)
	{
		std::vector<PlainGroup> groups;
		for (const std::set<int>& skin : skins)
		{
			groups.push_back(Close(forest, skin));
		}
		const auto touch = [](const PlainGroup& a, const PlainGroup& b) {
			return a.Anchor == b.Anchor || a.Closure.contains(b.Anchor) || b.Closure.contains(a.Anchor)
				|| std::ranges::any_of(a.Closure, [&](int node) { return b.Closure.contains(node); });
		};
		for (size_t a = 0; a < groups.size(); ++a)
		{
			for (size_t b = a + 1; b < groups.size(); ++b)
			{
				if (touch(groups[a], groups[b]))
				{
					std::set<int> joints = groups[a].Joints;
					joints.insert(groups[b].Joints.begin(), groups[b].Joints.end());
					groups[a] = Close(forest, std::move(joints));
					groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(b));
					a = static_cast<size_t>(-1); // from the start
					break;
				}
			}
		}
		return groups;
	}
}

TEST_CASE("Animation: skins that touch share a skeleton, whatever the hierarchy")
{
	Random random(20);
	RendererProject project;
	size_t merged = 0;
	for (int round = 0; round < 150; ++round)
	{
		// A random forest, its nodes in pre-order as the importer numbers them.
		const auto count = static_cast<int>(random.RangeInt(3, 16));
		Forest forest;
		std::vector<int> open = { -1 };
		for (int node = 0; node < count; ++node)
		{
			const auto keep = static_cast<size_t>(random.RangeInt(int64_t{ 1 }, static_cast<int64_t>(open.size())));
			open.resize(keep);
			forest.Parent.push_back(open.back());
			open.push_back(node);
		}
		std::vector<std::set<int>> skins(static_cast<size_t>(random.RangeInt(1, 5)));
		GltfBuilder document;
		AddSkinnedTriangle(document);
		document.Document["skins"] = Json::array();
		for (std::set<int>& skin : skins)
		{
			const int64_t size = random.RangeInt(1, 3);
			for (int64_t joint = 0; joint < size; ++joint)
			{
				skin.insert(static_cast<int>(random.RangeInt(0, count - 1)));
			}
			forest.Joints.insert(skin.begin(), skin.end());
			document.Document["skins"].push_back(Json{ { "joints", skin } });
		}
		const int times = document.Accessor<float>({ 0 }, GltfBuilder::Float, "SCALAR");
		const int moves = document.Accessor<float>({ 1, 0, 0 }, GltfBuilder::Float, "VEC3");
		Json animation{ { "samplers", Json::array({ Json{ { "input", times }, { "output", moves } } }) },
			            { "channels", Json::array() } };
		for (int node = 0; node < count; ++node)
		{
			if (random.RangeInt(0, 5) == 0)
			{
				forest.Animated.insert(node);
				animation["channels"].push_back(
					Json{ { "sampler", 0 }, { "target", Json{ { "node", node }, { "path", "translation" } } } });
			}
		}
		if (!forest.Animated.empty())
		{
			document.Document["animations"] = Json::array({ animation });
		}
		Json nodes = Json::array();
		Json roots = Json::array();
		for (int node = 0; node < count; ++node)
		{
			Json children = Json::array();
			for (int child = node + 1; child < count; ++child)
			{
				if (forest.Parent[static_cast<size_t>(child)] == node)
				{
					children.push_back(child);
				}
			}
			nodes.push_back(Json{ { "name", std::format("N{}", node) } });
			if (!children.empty())
			{
				nodes.back()["children"] = children;
			}
			if (forest.Parent[static_cast<size_t>(node)] < 0)
			{
				roots.push_back(node);
			}
		}
		for (size_t skin = 0; skin < skins.size(); ++skin)
		{
			roots.push_back(nodes.size());
			nodes.push_back(Json{ { "name", std::format("Mesh{}", skin) }, { "mesh", 0 }, { "skin", skin } });
		}
		document.Document["nodes"] = nodes;
		document.Document["scenes"] = Json::array({ Json{ { "nodes", roots } } });

		const std::string path = std::format("Assets/Forest{}.gltf", round);
		const Result<Ref<Asset>> loaded = Load(project, document.Text(), path.c_str());
		INFO(document.Document.dump());
		REQUIRE(loaded.HasValue());
		const auto model = std::static_pointer_cast<Model>(*loaded);

		std::map<std::set<std::string>, std::string> expected; // joints -> the entity with the animator
		const std::vector<PlainGroup> groups = GroupPlainly(forest, skins);
		merged += groups.size() < skins.size() ? 1 : 0;
		for (const PlainGroup& group : groups)
		{
			std::set<std::string> joints;
			for (const int node : group.Closure)
			{
				joints.insert(std::format("N{}", node));
			}
			expected[joints] = group.Anchor >= 0 ? std::format("N{}", group.Anchor) : std::string("(root)");
		}
		std::map<std::set<std::string>, std::string> found;
		for (const ModelAnimator& animator : model->GetAnimators())
		{
			if (!animator.Skeleton.IsValid())
			{
				continue;
			}
			const Ref<Skeleton> skeleton = project.Assets.GetAsset<Skeleton>(animator.Skeleton);
			REQUIRE(skeleton != nullptr);
			std::set<std::string> joints;
			for (const SkeletonJoint& joint : skeleton->GetJoints())
			{
				joints.insert(joint.Name);
				// The hierarchy is that of the nodes.
				const int parent = forest.Parent[static_cast<size_t>(std::stoi(joint.Name.substr(1)))];
				CHECK(
					(joint.Parent < 0 ? std::string() : skeleton->GetJoints()[static_cast<size_t>(joint.Parent)].Name)
					== (parent >= 0 && joint.Parent >= 0 ? std::format("N{}", parent) : std::string()));
			}
			found[joints] = animator.Node >= 0 ? model->GetNodes()[static_cast<size_t>(animator.Node)].Name : "(root)";
		}
		CHECK(found == expected);
	}
	CHECK(merged > 20);
}

TEST_CASE("Animation: files with impossible sizes are errors and are not read")
{
	const auto accessor = [](std::string_view changes) {
		GltfBuilder document;
		AddSkinnedTriangle(document);
		document.Document["nodes"] = Json::parse(R"([ { "mesh": 0 } ])");
		document.Document["meshes"][0]["primitives"][0]["indices"] =
			document.Accessor<uint16_t>({ 0, 1, 2 }, GltfBuilder::UnsignedShort, "SCALAR");
		document.Document["accessors"].back().merge_patch(Json::parse(changes));
		return LoadError(document);
	};
	CHECK(accessor("{}").empty());
	// 2 * (2^63 - 1) + 2 is 0 in 64 bits.
	CHECK(accessor(R"({ "count": 9223372036854775807 })").find("impossible count") != std::string::npos);
	CHECK(accessor(R"({ "count": 4611686018427387905 })").find("impossible count") != std::string::npos);
	CHECK(accessor(R"({ "byteOffset": 9223372036854775807 })").find("impossible count") != std::string::npos);
	CHECK(
		accessor(R"({ "sparse": { "count": 9223372036854775807, "indices": { "bufferView": 0, "componentType": 5123 },
		"values": { "bufferView": 0 } } })")
			.find("impossible count")
		!= std::string::npos);

	// Sparse indices in a buffer view that lies outside its buffer.
	GltfBuilder document;
	AddSkinnedTriangle(document);
	document.Document["nodes"] = Json::parse(R"([ { "mesh": 0 } ])");
	document.Document["bufferViews"].push_back(
		Json{ { "buffer", 0 }, { "byteOffset", 1 << 30 }, { "byteLength", 1 << 20 } });
	const size_t view = document.Document["bufferViews"].size() - 1;
	document.Document["accessors"][0]["sparse"] =
		Json{ { "count", 1 },
		      { "indices", Json{ { "bufferView", view }, { "componentType", 5123 } } },
		      { "values", Json{ { "bufferView", 0 } } } };
	CHECK(LoadError(document).find("beyond its buffer") != std::string::npos);
}

TEST_CASE("Animation: a hierarchy too deep to walk is an error and one within the limit loads")
{
	GltfBuilder document;
	AddSkinnedTriangle(document);
	document.Document["nodes"] = MakeChain(50'000);
	document.Document["scenes"] = Json::parse(R"([ { "nodes": [ 0 ] } ])");
	CHECK(LoadError(document).find("nested more than") != std::string::npos);

	document.Document["nodes"] = MakeChain(2'000);
	document.Document["nodes"].back()["mesh"] = 0;
	RendererProject project;
	const Result<Ref<Asset>> loaded = Load(project, document.Text());
	REQUIRE(loaded.HasValue());
	const auto model = std::static_pointer_cast<Model>(*loaded);
	CHECK(model->GetNodes().size() == 2'000);
	World world(project.Types.Registry);
	CHECK(ModelUtils::Instantiate(world, *model).HasValue());
	CHECK(world.GetEntityCount() == 2'001);
}

TEST_CASE("Animation: a scene that lists a node many times gets it once")
{
	GltfBuilder document;
	AddSkinnedTriangle(document);
	document.Document["nodes"] = MakeChain(100);
	document.Document["scenes"] = Json::array({ Json{ { "nodes", std::vector<int>(100'000, 0) } } });
	RendererProject project;
	const Result<Ref<Asset>> loaded = Load(project, document.Text());
	REQUIRE(loaded.HasValue());
	CHECK(std::static_pointer_cast<Model>(*loaded)->GetNodes().size() == 100);
}

TEST_CASE("Animation: data that is referred to again and again runs into the budget" * doctest::test_suite("slow"))
{
	// Keys without a byte behind them (glTF: zeros), more than fit.
	GltfBuilder keys;
	AddSkinnedTriangle(keys);
	keys.Document["nodes"] = MakeChain(2);
	for (const char* type : { "VEC3", "SCALAR" })
	{
		keys.Document["accessors"].push_back(
			Json{ { "componentType", 5126 }, { "count", 4'000'000'000 }, { "type", type } });
	}
	keys.Document["animations"] = Json::parse(R"([ { "samplers": [ { "input": 4, "output": 3 } ],
		"channels": [ { "sampler": 0, "target": { "node": 1, "path": "scale" } } ] } ])");
	CHECK(LoadError(keys).find("does not fit into memory") != std::string::npos);

	// One mesh of a hundred thousand vertices, drawn with each of a thousand skins.
	GltfBuilder meshes;
	const std::vector<float> zeros(300'000, 0.0f);
	const int positions = meshes.Accessor<float>(zeros, GltfBuilder::Float, "VEC3");
	const auto shared = [&](int componentType) {
		meshes.Document["accessors"].push_back(
			Json{ { "componentType", componentType }, { "count", 100'000 }, { "type", "VEC4" } });
		return meshes.Document["accessors"].size() - 1;
	};
	const size_t joints = shared(GltfBuilder::UnsignedByte);
	const size_t weights = shared(GltfBuilder::Float);
	meshes.Document["meshes"] = Json::array({ Json{ { "primitives", Json::array({ Json::object() }) } } });
	meshes.Document["meshes"][0]["primitives"][0]["attributes"] =
		Json{ { "POSITION", positions }, { "JOINTS_0", joints }, { "WEIGHTS_0", weights } };
	meshes.Document["nodes"] = MakeChain(2);
	meshes.Document["skins"] = Json::array();
	for (int skin = 0; skin < 1'000; ++skin)
	{
		meshes.Document["skins"].push_back(Json{ { "joints", Json::array({ 1 }) } });
		meshes.Document["nodes"].push_back(Json{ { "mesh", 0 }, { "skin", skin } });
	}
	CHECK(LoadError(meshes).find("does not fit into memory") != std::string::npos);
}

TEST_CASE("Animation: morph targets that cost a file nothing run into the budget" * doctest::test_suite("slow"))
{
	// One accessor of a hundred thousand vertices as each of a thousand targets.
	GltfBuilder dense;
	const int positions = dense.Accessor<float>(std::vector<float>(300'000, 1.0f), GltfBuilder::Float, "VEC3");
	Json primitive{ { "attributes", Json{ { "POSITION", positions }, { "NORMAL", positions } } } };
	primitive["targets"] = Json::array();
	for (int target = 0; target < 1'000; ++target)
	{
		primitive["targets"].push_back(Json{ { "POSITION", positions } });
	}
	dense.Document["meshes"] = Json::array({ Json{ { "primitives", Json::array({ primitive }) } } });
	dense.Document["nodes"] = Json::array({ Json{ { "mesh", 0 } } });
	CHECK(LoadError(dense).find("does not fit into memory") != std::string::npos);

	// Three vertices, moved by three thousand targets and named by a million corners. Without normals each corner gets
	// a vertex of its own, and with it a copy of what every target does to it.
	GltfBuilder corners;
	const int triangle = corners.Accessor<float>({ 0, 0, 0, 1, 0, 0, 0, 1, 0 }, GltfBuilder::Float, "VEC3");
	std::vector<uint8_t> indices(999'999);
	for (size_t index = 0; index < indices.size(); ++index)
	{
		indices[index] = static_cast<uint8_t>(index % 3);
	}
	const int faces = corners.Accessor<uint8_t>(indices, GltfBuilder::UnsignedByte, "SCALAR");
	primitive = Json{ { "attributes", Json{ { "POSITION", triangle } } }, { "indices", faces } };
	primitive["targets"] = Json::array();
	for (int target = 0; target < 3'000; ++target)
	{
		primitive["targets"].push_back(Json{ { "POSITION", triangle } });
	}
	corners.Document["meshes"] = Json::array({ Json{ { "primitives", Json::array({ primitive }) } } });
	corners.Document["nodes"] = Json::array({ Json{ { "mesh", 0 } } });
	CHECK(LoadError(corners).find("does not fit into memory") != std::string::npos);
}

TEST_CASE("Animation: many skins, clips and events take time in proportion" * doctest::test_suite("slow"))
{
	// Skins that all reach from one end of a deep hierarchy to the other.
	GltfBuilder skins;
	AddSkinnedTriangle(skins);
	skins.Document["nodes"] = MakeChain(1'000);
	skins.Document["skins"] = Json::array();
	for (int skin = 0; skin < 2'000; ++skin)
	{
		skins.Document["skins"].push_back(Json{ { "joints", Json::array({ 999 - skin % 400, 1 + skin % 400 }) } });
		skins.Document["nodes"].push_back(Json{ { "mesh", 0 }, { "skin", skin } });
	}
	RendererProject project;
	const Result<Ref<Asset>> many = Load(project, skins.Text());
	REQUIRE(many.HasValue());
	CHECK(std::static_pointer_cast<Model>(*many)->GetSubAssetHandles(AssetType::Skeleton).size() == 1);

	// Skins beside each other, each with a skeleton of its own.
	GltfBuilder crowd;
	AddSkinnedTriangle(crowd);
	crowd.Document["nodes"] = Json::array();
	crowd.Document["skins"] = Json::array();
	for (int person = 0; person < 2'000; ++person)
	{
		const int first = person * 3;
		crowd.Document["nodes"].push_back(Json{ { "children", Json::array({ first + 1, first + 2 }) } });
		crowd.Document["nodes"].push_back(Json{ { "name", "Hips" } });
		crowd.Document["nodes"].push_back(Json{ { "mesh", 0 }, { "skin", person } });
		crowd.Document["skins"].push_back(Json{ { "joints", Json::array({ first + 1 }) } });
	}
	RendererProject second;
	const Result<Ref<Asset>> persons = Load(second, crowd.Text());
	REQUIRE(persons.HasValue());
	CHECK(std::static_pointer_cast<Model>(*persons)->GetSubAssetHandles(AssetType::Skeleton).size() == 2'000);

	// Clips that each repeat what is wrong with a sidecar file, which is a lot.
	GltfBuilder clips;
	AddSkinnedTriangle(clips);
	clips.Document["nodes"] = MakeChain(2);
	const int times = clips.Accessor<float>({ 0, 1 }, GltfBuilder::Float, "SCALAR");
	const int moves = clips.Accessor<float>({ 0, 0, 0, 1, 0, 0 }, GltfBuilder::Float, "VEC3");
	clips.Document["animations"] = Json::array();
	Json sidecar{ { "Clips", Json::object() } };
	for (int clip = 0; clip < 2'000; ++clip)
	{
		clips.Document["animations"].push_back(Json{
			{ "name", std::format("Clip{}", clip) },
			{ "samplers", Json::array({ Json{ { "input", times }, { "output", moves } } }) },
			{ "channels",
		      Json::array(
				  { Json{ { "sampler", 0 }, { "target", Json{ { "node", 1 }, { "path", "translation" } } } } }) } });
		sidecar["Clips"][std::format("Nobody{}", clip)] = Json::object();
	}
	RendererProject third;
	third.Directory.WriteFile("Assets/T.ganim", sidecar.dump());
	const Result<Ref<Asset>> played = Load(third, clips.Text());
	REQUIRE(played.HasValue());
	const auto handles = std::static_pointer_cast<Model>(*played)->GetSubAssetHandles(AssetType::AnimationClip);
	REQUIRE(handles.size() == 2'000);
	CHECK(third.Assets.GetAsset<AnimationClip>(handles.back())->GetProblems().size() == 9);
}

// Random damage to the test rig and its events. GB_FUZZ_ROUNDS and GB_FUZZ_SEED run more of it (under sanitizers).
TEST_CASE("Animation: damaged rigs load or are errors" * doctest::test_suite("slow"))
{
	const auto fromEnvironment = [](const char* name, long fallback) {
		const char* text = std::getenv(name);
		return text != nullptr ? std::strtol(text, nullptr, 10) : fallback;
	};
	const long rounds = fromEnvironment("GB_FUZZ_ROUNDS", 150);
	Random random(static_cast<uint64_t>(fromEnvironment("GB_FUZZ_SEED", 1)));

	const auto read = [](const char* name) {
		std::ifstream file(std::filesystem::path(GB_TEST_ASSETS_DIR) / "Models" / name, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(file), {});
	};
	const std::string rig = read("Rig.glb");
	const std::string events = read("Rig.ganim");
	REQUIRE(rig.size() > 1000);
	const auto length = [&](size_t offset) {
		uint32_t value = 0;
		std::memcpy(&value, rig.data() + offset, sizeof(value));
		return static_cast<size_t>(value);
	};
	const size_t jsonEnd = 20 + length(12);
	const Json document = Json::parse(rig.substr(20, length(12)));

	const std::vector<std::string> values = {
		"0",    "1",     "-1",        "2147483647", "4294967296", "9223372036854775807",
		"1e38", "-1e39", "1e-45",     "null",       "\"\"",       "[]",
		"{}",   "true",  "[0, 0, 0]", "\"STEP\"",   "3",          "5126",
		"5121", "0.5",   "[1, 1]",    "[ 0 ]",      "255",        "65536"
	};
	const auto pick = [&](size_t size) {
		return static_cast<size_t>(random.RangeInt(int64_t{ 0 }, static_cast<int64_t>(size) - 1));
	};
	// Replaces, removes or copies one value somewhere in `json`.
	const auto damage = [&](Json& json) {
		std::vector<Json::json_pointer> places;
		const Json flat = json.flatten();
		for (const auto& [pointer, value] : flat.items())
		{
			places.emplace_back(pointer);
		}
		if (places.empty())
		{
			return;
		}
		Json::json_pointer place = places[pick(places.size())];
		for (int64_t up = random.RangeInt(0, 3); up > 0 && !place.empty(); --up)
		{
			place = place.parent_pointer();
		}
		if (place.empty() || !json.contains(place))
		{
			return;
		}
		switch (random.RangeInt(0, 3))
		{
			case 0:
			{
				Json& parent = json.at(place.parent_pointer());
				if (parent.is_object())
				{
					parent.erase(place.back());
				}
				break;
			}
			case 1:
			{
				const Json::json_pointer other = places[pick(places.size())];
				if (json.contains(other))
				{
					const Json copy = json.at(other);
					json.at(place) = copy;
				}
				break;
			}
			default:
				json.at(place) = Json::parse(values[pick(values.size())], nullptr, false);
				break;
		}
	};

	RendererProject project;
	size_t loads = 0;
	for (long round = 0; round < rounds; ++round)
	{
		std::string file = rig;
		std::string sidecar = events;
		if (round % 3 == 0)
		{
			// Any bytes of the file, more often those of the numbers.
			for (int64_t left = random.RangeInt(1, 24); left > 0; --left)
			{
				const size_t start = random.RangeInt(0, 3) == 0 ? 0 : jsonEnd;
				file[start + pick(file.size() - start)] = static_cast<char>(random.RangeInt(0, 255));
			}
		}
		else
		{
			Json changed = document;
			for (int64_t left = random.RangeInt(1, 4); left > 0; --left)
			{
				damage(changed);
			}
			std::string json = changed.dump(-1, ' ', false, Json::error_handler_t::replace);
			json.resize((json.size() + 3) / 4 * 4, ' ');
			const auto size = static_cast<uint32_t>(json.size());
			file = rig.substr(0, 12) + std::string(reinterpret_cast<const char*>(&size), 4) + rig.substr(16, 4) + json
				+ rig.substr(jsonEnd);
			const auto total = static_cast<uint32_t>(file.size());
			std::memcpy(file.data() + 8, &total, sizeof(total));
		}
		if (round % 4 == 0)
		{
			Json changed = Json::parse(events);
			damage(changed);
			sidecar = changed.dump(-1, ' ', false, Json::error_handler_t::replace);
			if (round % 8 == 0)
			{
				sidecar[pick(sidecar.size())] = static_cast<char>(random.RangeInt(0, 255));
			}
		}
		const std::string name = std::format("Assets/F{}", round);
		project.Directory.WriteFile(name + ".ganim", sidecar);
		const Result<Ref<Asset>> loaded = Load(project, file, (name + ".glb").c_str());
		for (const char* extension : { ".glb", ".glb.meta", ".ganim" })
		{
			std::filesystem::remove(project.Directory.GetPath() / (name + extension));
		}
		if (!loaded)
		{
			CHECK_FALSE(loaded.GetError().Message.empty());
			continue;
		}
		++loads;
		// What loads can be placed in a world and played.
		World world(project.Types.Registry);
		const Result<Entity> root = ModelUtils::Instantiate(world, *std::static_pointer_cast<Model>(*loaded));
		CHECK(root.HasValue());
		REQUIRE(world.GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
		REQUIRE(AttachAnimation(world, { &project.Assets }).HasValue());
		REQUIRE(world.GetScheduler().AddSystem(CreateScope<RenderExtractionSystem>()).HasValue());
		for (const entt::entity handle : world.View<AnimatorComponent>())
		{
			AnimatorComponent& animator = world.GetRegistry().get<AnimatorComponent>(handle);
			animator.RootMotion = RootMotionMode::ApplyToTransform;
			animator.Layers.clear();
			for (const UUID clip : animator.Clips)
			{
				AnimationLayer& layer = animator.Layers.emplace_back();
				layer.Clip = clip;
				layer.Weight = 0.5f;
				layer.BlendMode =
					animator.Layers.size() % 2 == 0 ? AnimationBlendMode::Additive : AnimationBlendMode::Override;
			}
		}
		for (int tick = 0; tick < 3; ++tick)
		{
			world.Tick(TimeStep(0.3f));
		}
		for (const RenderDrawItem& item : RenderExtractionSystem::Find(world)->GetRenderScene().DrawItems)
		{
			const Ref<MeshSource> mesh = project.Assets.GetAsset<MeshSource>(item.Mesh);
			if (item.Pose < 0 || mesh == nullptr || !mesh->GetData().Skin)
			{
				continue;
			}
			const RenderPose& pose =
				RenderExtractionSystem::Find(world)->GetRenderScene().Poses[static_cast<size_t>(item.Pose)];
			const Ref<Skeleton> skeleton = project.Assets.GetAsset<Skeleton>(pose.Skeleton);
			REQUIRE(skeleton != nullptr);
			REQUIRE(pose.Current.size() == skeleton->GetJointCount());
			CHECK(mesh->GetData().Skin->JointBounds.size() == skeleton->GetJointCount());
		}
	}
	CHECK(loads > 0);
	MESSAGE("of ", rounds, " damaged files ", loads, " load");
}

TEST_CASE("Animation: any number in an animator gives a pose that can be drawn")
{
	constexpr double Infinity = std::numeric_limits<double>::infinity();
	constexpr std::array<double, 12> Numbers = { std::numeric_limits<double>::quiet_NaN(),
		                                         Infinity,
		                                         -Infinity,
		                                         1e300,
		                                         -1e300,
		                                         3e38,
		                                         -3e38,
		                                         1e-40,
		                                         -1.0,
		                                         -0.0,
		                                         0.0,
		                                         1e9 };
	AnimationScene scene;
	const auto isFinite = [](const auto& value) {
		for (int axis = 0; axis < value.length(); ++axis)
		{
			if (!std::isfinite(value[axis]))
			{
				return false;
			}
		}
		return true;
	};
	const auto check = [&] {
		scene.Step(3, 1.0f / 60.0f);
		const std::vector<JointPose> pose = ReadPose(scene.Animator.GetComponent<PoseComponent>(), 21);
		REQUIRE(pose.size() == 21);
		for (const JointPose& joint : pose)
		{
			REQUIRE(isFinite(joint.Translation));
			REQUIRE(isFinite(joint.Rotation));
			REQUIRE(isFinite(joint.Scale));
		}
		const TransformComponent& transform = scene.Animator.GetComponent<TransformComponent>();
		REQUIRE(isFinite(transform.Translation));
		REQUIRE(isFinite(transform.Rotation));
	};
	// Every number of a layer, alone and in pairs.
	using Change = void (*)(AnimationLayer&, double);
	constexpr std::array<Change, 8> Changes = {
		[](AnimationLayer& layer, double number) { layer.Time = number; },
		[](AnimationLayer& layer, double number) { layer.Speed = static_cast<float>(number); },
		[](AnimationLayer& layer, double number) { layer.Weight = static_cast<float>(number); },
		[](AnimationLayer& layer, double number) { layer.Fade.Duration = static_cast<float>(number); },
		[](AnimationLayer& layer, double number) { layer.Fade.Elapsed = static_cast<float>(number); },
		[](AnimationLayer& layer, double number) { layer.Fade.Time = number; },
		[](AnimationLayer& layer, double number) { layer.Fade.Speed = static_cast<float>(number); },
		[](AnimationLayer& layer, double number) { layer.Mask.Weights = { { "Spine", static_cast<float>(number) } }; },
	};
	const AnimatorComponent plain = scene.Component();
	for (const RootMotionMode rootMotion : { RootMotionMode::Extract, RootMotionMode::ApplyToTransform })
	{
		for (size_t first = 0; first < Changes.size(); ++first)
		{
			for (size_t second = first; second < Changes.size(); ++second)
			{
				for (size_t number = 0; number < Numbers.size(); ++number)
				{
					AnimatorComponent& animator = scene.Component();
					animator = plain;
					animator.RootMotion = rootMotion;
					animator.Layers.resize(2);
					animator.Layers[0].Clip = scene.Clip("walk");
					animator.Layers[1].Clip = scene.Clip("turn");
					animator.Layers[1].BlendMode =
						number % 2 == 0 ? AnimationBlendMode::Additive : AnimationBlendMode::Override;
					for (AnimationLayer& layer : animator.Layers)
					{
						layer.Fade.TargetClip = scene.Clip("idle");
						layer.Fade.Duration = 1.0f;
						Changes[first](layer, Numbers[number]);
						Changes[second](layer, Numbers[(number + first) % Numbers.size()]);
					}
					CAPTURE(first);
					CAPTURE(second);
					CAPTURE(number);
					check();
				}
			}
		}
	}
}
