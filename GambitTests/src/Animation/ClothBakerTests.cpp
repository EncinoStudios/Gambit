#include <doctest/doctest.h>

#include "Gambit/Animation/ClothBaker.h"
#include "Gambit/Renderer/MeshFactory.h"

#include <algorithm>
#include <array>
#include <limits>
#include <numeric>

using namespace Gambit;

namespace
{
	// A flat square of 1 m in XZ at the origin's height `height`, of `cells` by `cells` quads.
	MeshData Sheet(uint32_t cells, float height = 0.0f)
	{
		MeshData mesh = MeshFactory::CreatePlane(glm::vec2(1.0f), cells);
		for (glm::vec3& position : mesh.Positions)
		{
			position.y += height;
		}
		mesh.Bounds.Min.y += height;
		mesh.Bounds.Max.y += height;
		return mesh;
	}

	ClothBake Bake(const MeshData& mesh, const ClothSettings& settings)
	{
		Result<std::optional<ClothBake>> baked = BakeCloth(mesh, settings);
		const std::string problem = baked.HasValue() ? std::string() : baked.GetError().Message;
		REQUIRE_MESSAGE(baked.HasValue(), problem);
		REQUIRE(baked->has_value());
		return std::move(**baked);
	}

	std::span<const glm::vec3> Frame(const ClothBake& bake, uint32_t frame)
	{
		return std::span(bake.Positions).subspan(size_t{ frame } * bake.VertexCount, bake.VertexCount);
	}

	// The largest share by which an edge of a triangle is longer than in the mesh, in any frame.
	float LargestStretch(const MeshData& mesh, const ClothBake& bake)
	{
		float largest = 0.0f;
		const auto frames = static_cast<uint32_t>(bake.Positions.size() / bake.VertexCount);
		for (uint32_t frame = 0; frame < frames; ++frame)
		{
			for (size_t first = 0; first + 2 < mesh.Indices.size(); first += 3)
			{
				for (size_t i = 0; i < 3; ++i)
				{
					const uint32_t a = mesh.Indices[first + i];
					const uint32_t b = mesh.Indices[first + (i + 1) % 3];
					const float rest = glm::distance(mesh.Positions[a], mesh.Positions[b]);
					const float length = glm::distance(
						Frame(bake, frame)[mesh.GetSourceVertex(a)], Frame(bake, frame)[mesh.GetSourceVertex(b)]);
					largest = std::max(largest, length / rest - 1.0f);
				}
			}
		}
		return largest;
	}

	// How long the edges of the triangles are in a frame, as shares of their lengths in the mesh.
	struct EdgeLengths
	{
		float Mean = 0.0f;
		float ShortestTwentieth = 0.0f; // one edge in twenty is shorter than this
	};

	EdgeLengths MeasureEdges(const MeshData& mesh, std::span<const glm::vec3> frame)
	{
		std::vector<float> ratios;
		for (size_t index = 0; index < mesh.Indices.size(); ++index)
		{
			const uint32_t a = mesh.Indices[index];
			const uint32_t b = mesh.Indices[index % 3 == 2 ? index - 2 : index + 1];
			ratios.push_back(
				glm::distance(frame[mesh.GetSourceVertex(a)], frame[mesh.GetSourceVertex(b)])
				/ glm::distance(mesh.Positions[a], mesh.Positions[b]));
		}
		std::ranges::sort(ratios);
		return { std::accumulate(ratios.begin(), ratios.end(), 0.0f) / static_cast<float>(ratios.size()),
			     ratios[ratios.size() / 20] };
	}

	float Furthest(std::span<const glm::vec3> a, std::span<const glm::vec3> b)
	{
		float distance = 0.0f;
		for (size_t vertex = 0; vertex < a.size(); ++vertex)
		{
			distance = std::max(distance, glm::distance(a[vertex], b[vertex]));
		}
		return distance;
	}

	// The sheet hung up by one edge in a gusty wind.
	ClothSettings Flag()
	{
		ClothSettings settings;
		settings.Frames = 30;
		settings.Substeps = 10;
		settings.Warmup = 0.5f;
		settings.PinBoxes = { { glm::vec3(-0.51f, -1.0f, -1.0f), glm::vec3(-0.49f, 1.0f, 1.0f) } };
		settings.Wind = { 7.0f, 0.0f, 1.0f };
		settings.Gust = 0.7f;
		settings.Drag = 3.0f;
		settings.Seed = 11;
		return settings;
	}
}

TEST_CASE("Animation: cloth keeps its pins where they are and does not stretch beyond the bound")
{
	const MeshData mesh = Sheet(10);
	const ClothSettings settings = Flag();
	const ClothBake bake = Bake(mesh, settings);
	CHECK(bake.VertexCount == mesh.Positions.size());
	CHECK(bake.ParticleCount == 121);
	CHECK(bake.PinnedCount == 11);
	REQUIRE(bake.Positions.size() == size_t{ bake.VertexCount } * settings.Frames);
	REQUIRE(bake.Normals.size() == bake.Positions.size());
	size_t moved = 0;
	for (uint32_t frame = 0; frame < settings.Frames; ++frame)
	{
		for (size_t vertex = 0; vertex < mesh.Positions.size(); ++vertex)
		{
			if (mesh.Positions[vertex].x < -0.49f)
			{
				moved += Frame(bake, frame)[vertex] == mesh.Positions[vertex] ? 0 : 1;
			}
			CHECK(
				glm::length(bake.Normals[size_t{ frame } * bake.VertexCount + vertex])
				== doctest::Approx(1.0f).epsilon(0.001));
		}
	}
	CHECK(moved == 0);
	// It hangs and waves: it is not where it was.
	CHECK(Furthest(Frame(bake, 0), mesh.Positions) > 0.2f);
	CHECK(Furthest(Frame(bake, 0), Frame(bake, 15)) > 0.02f);
	CHECK(LargestStretch(mesh, bake) < 0.1f);
	CHECK(bake.LargestStretch < 0.1f);

	// Stiffness and the strain limit hold a heavy sag too.
	ClothSettings heavy = Flag();
	heavy.Gravity = { 0.0f, -100.0f, 0.0f };
	CHECK(LargestStretch(mesh, Bake(mesh, heavy)) < 0.12f);
}

TEST_CASE("Animation: cloth bakes the same frames twice and other ones with another seed")
{
	const MeshData mesh = Sheet(6);
	const ClothSettings settings = Flag();
	const ClothBake first = Bake(mesh, settings);
	const ClothBake second = Bake(mesh, settings);
	CHECK(first.Positions == second.Positions);
	CHECK(first.Normals == second.Normals);
	ClothSettings other = settings;
	other.Seed = 12;
	CHECK(Bake(mesh, other).Positions != first.Positions);
}

TEST_CASE("Animation: a looped cloth bake leads from its last frame into its first")
{
	const MeshData mesh = Sheet(8);
	ClothSettings settings = Flag();
	settings.Frames = 45;
	const auto steps = [](const ClothBake& bake, uint32_t frames) {
		float largest = 0.0f;
		for (uint32_t frame = 0; frame + 1 < frames; ++frame)
		{
			largest = std::max(largest, Furthest(Frame(bake, frame), Frame(bake, frame + 1)));
		}
		return std::pair(largest, Furthest(Frame(bake, frames - 1), Frame(bake, 0)));
	};
	const auto [largest, around] = steps(Bake(mesh, settings), settings.Frames);
	CHECK(around <= 1.2f * largest);
	// And the first frame is not a copy of the last.
	CHECK(around > 0.0f);

	// Without the loop the way back is a jump: a sheet let fall from its flat shape ends far from where it began.
	ClothSettings once = settings;
	once.Loop = false;
	once.Warmup = 0.0f;
	once.Wind = glm::vec3(0.0f);
	once.Frames = 15;
	const auto [onceLargest, onceAround] = steps(Bake(mesh, once), once.Frames);
	CHECK(onceAround > 2.0f * onceLargest);
}

// D-153: point by point, the way from one pose into another leads through poses of a smaller cloth.
TEST_CASE("Animation: cloth keeps its size where a loop closes")
{
	const MeshData mesh = Sheet(12);
	ClothSettings settings = Flag();
	settings.Frames = 40;
	settings.Wind = { 9.0f, 0.0f, 0.8f };
	settings.Seed = 3;
	for (const uint32_t blended : { 10u, 40u })
	{
		CAPTURE(blended);
		settings.Loop = true;
		settings.BlendFrames = blended;
		const ClothBake loop = Bake(mesh, settings);
		settings.Loop = false;
		const ClothBake free = Bake(mesh, settings);
		EdgeLengths shortest{ 1.0f, 1.0f }; // of the frames of the simulation itself
		float jerk = 0.0f;
		float freeJerk = 0.0f;
		for (uint32_t frame = 0; frame < settings.Frames; ++frame)
		{
			const EdgeLengths edges = MeasureEdges(mesh, Frame(free, frame));
			shortest.Mean = std::min(shortest.Mean, edges.Mean);
			shortest.ShortestTwentieth = std::min(shortest.ShortestTwentieth, edges.ShortestTwentieth);
			for (uint32_t vertex = 0; vertex < loop.VertexCount && frame >= 1 && frame + 1 < settings.Frames; ++vertex)
			{
				const auto turn = [&](const ClothBake& bake) {
					return glm::length(
						Frame(bake, frame - 1)[vertex] - 2.0f * Frame(bake, frame)[vertex]
						+ Frame(bake, frame + 1)[vertex]);
				};
				jerk = std::max(jerk, turn(loop));
				freeJerk = std::max(freeJerk, turn(free));
			}
		}
		for (uint32_t frame = 0; frame < settings.Frames; ++frame)
		{
			CAPTURE(frame);
			const EdgeLengths edges = MeasureEdges(mesh, Frame(loop, frame));
			CHECK(edges.Mean > shortest.Mean - 0.005f);
			CHECK(edges.ShortestTwentieth > shortest.ShortestTwentieth - 0.03f);
		}
		// Nor does it twitch from one frame to the next more than the cloth does by itself.
		CHECK(jerk < 1.2f * freeJerk);
		CHECK(loop.LargestStretch < 0.1f);
	}
}

TEST_CASE("Animation: cloth does not pass through colliders")
{
	// A sheet that falls from 1 m onto something on a floor.
	const MeshData mesh = Sheet(12, 1.0f);
	ClothSettings settings;
	settings.Frames = 45;
	settings.Substeps = 15;
	settings.Warmup = 0.0f;
	settings.Loop = false;
	ClothCollider floor;
	floor.Shape = ClothColliderShape::Plane;
	ClothCollider shape;
	shape.Position = { 0.0f, 0.4f, 0.0f };
	shape.Radius = 0.25f;
	shape.Height = 0.3f;
	shape.HalfExtents = { 0.25f, 0.2f, 0.25f };

	// How far a point is outside `shape` around `centre`.
	std::function<float(const glm::vec3&)> outside;
	SUBCASE("a sphere")
	{
		outside = [](const glm::vec3& point) { return glm::length(point) - 0.25f; };
	}
	SUBCASE("a box")
	{
		shape.Shape = ClothColliderShape::Box;
		outside = [](const glm::vec3& point) {
			const glm::vec3 beyond = glm::abs(point) - glm::vec3(0.25f, 0.2f, 0.25f);
			return std::max({ beyond.x, beyond.y, beyond.z });
		};
	}
	SUBCASE("a capsule lying along x")
	{
		shape.Shape = ClothColliderShape::Capsule;
		shape.Rotation = glm::quat(0.70710678f, 0.0f, 0.0f, 0.70710678f);
		outside = [](const glm::vec3& point) {
			const glm::vec3 axis(std::clamp(point.x, -0.15f, 0.15f), 0.0f, 0.0f);
			return glm::distance(point, axis) - 0.25f;
		};
	}
	SUBCASE("a sphere that moves along keys")
	{
		shape.Keys = { { 0.0f, { -0.6f, 0.4f, 0.0f }, {} }, { 1.5f, { 0.6f, 0.4f, 0.0f }, {} } };
		for (ClothColliderKey& key : shape.Keys)
		{
			key.Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		}
		outside = [](const glm::vec3& point) { return glm::length(point) - 0.25f; };
	}
	settings.Colliders = { floor, shape };
	const ClothBake bake = Bake(mesh, settings);

	float lowest = std::numeric_limits<float>::max();
	float nearest = std::numeric_limits<float>::max();
	for (uint32_t frame = 0; frame < settings.Frames; ++frame)
	{
		const float time = static_cast<float>(frame) / settings.FrameRate;
		const glm::vec3 centre = shape.Keys.empty()
			? shape.Position
			: glm::mix(shape.Keys[0].Position, shape.Keys[1].Position, std::min(time / 1.5f, 1.0f));
		for (const glm::vec3& point : Frame(bake, frame))
		{
			lowest = std::min(lowest, point.y);
			nearest = std::min(nearest, outside(point - centre));
		}
	}
	CHECK(lowest >= 0.0f);
	// The floor and the shape are solved one after the other, so a corner between them gives a little.
	CHECK(nearest > -0.001f);
	CHECK(nearest < 0.05f); // it did touch
}

TEST_CASE("Animation: cloth moves split vertices as one and keeps hard edges hard")
{
	const MeshData cube = MeshFactory::CreateCube(glm::vec3(0.5f));
	ClothSettings settings;
	settings.Frames = 10;
	settings.Substeps = 5;
	settings.Warmup = 0.0f;
	settings.Loop = false;
	settings.PinAbove = 0.2f;
	const ClothBake bake = Bake(cube, settings);
	CHECK(bake.VertexCount == 24);
	CHECK(bake.ParticleCount == 8);
	CHECK(bake.PinnedCount == 4);
	size_t apart = 0;
	size_t smoothed = 0;
	for (uint32_t frame = 0; frame < settings.Frames; ++frame)
	{
		for (size_t a = 0; a < cube.Positions.size(); ++a)
		{
			for (size_t b = 0; b < a; ++b)
			{
				if (cube.Positions[a] == cube.Positions[b])
				{
					apart += Frame(bake, frame)[a] == Frame(bake, frame)[b] ? 0 : 1;
					const size_t at = size_t{ frame } * bake.VertexCount;
					smoothed += glm::dot(bake.Normals[at + a], bake.Normals[at + b]) > 0.999f ? 1 : 0;
				}
			}
		}
	}
	CHECK(apart == 0);
	CHECK(smoothed == 0);
}

TEST_CASE("Animation: a cloth bake reports its progress and stops when told to")
{
	const MeshData mesh = Sheet(4);
	ClothSettings settings = Flag();
	std::vector<float> fractions;
	Result<std::optional<ClothBake>> baked = BakeCloth(mesh, settings, [&fractions](float fraction) {
		fractions.push_back(fraction);
		return true;
	});
	REQUIRE((baked.HasValue() && baked->has_value()));
	REQUIRE(fractions.size() > 2);
	CHECK(std::ranges::is_sorted(fractions));
	CHECK(fractions.front() == 0.0f);
	CHECK(fractions.back() == 1.0f);

	uint32_t calls = 0;
	baked = BakeCloth(mesh, settings, [&calls](float) { return ++calls < 3; });
	REQUIRE(baked.HasValue());
	CHECK_FALSE(baked->has_value());
	CHECK(calls == 3);
}

TEST_CASE("Animation: cloth settings and meshes that cannot be baked are refused")
{
	const MeshData mesh = Sheet(2);
	const auto refused = [](const MeshData& data, const ClothSettings& settings, std::string_view expected) {
		const Result<std::optional<ClothBake>> baked = BakeCloth(data, settings);
		REQUIRE_FALSE(baked.HasValue());
		CAPTURE(baked.GetError().Message);
		CHECK(baked.GetError().Message.find(expected) != std::string::npos);
	};
	const auto with = [](auto change) {
		ClothSettings settings;
		change(settings);
		return settings;
	};
	refused(mesh, with([](ClothSettings& s) { s.Frames = 1; }), "frames");
	refused(mesh, with([](ClothSettings& s) { s.FrameRate = 0.0f; }), "frameRate");
	refused(mesh, with([](ClothSettings& s) { s.Substeps = 0; }), "substeps");
	refused(mesh, with([](ClothSettings& s) { s.Stiffness = 2.0f; }), "stiffness");
	refused(mesh, with([](ClothSettings& s) { s.Damping = std::numeric_limits<float>::quiet_NaN(); }), "damping");
	refused(mesh, with([](ClothSettings& s) { s.Wind.x = std::numeric_limits<float>::infinity(); }), "wind");
	refused(mesh, with([](ClothSettings& s) { s.BlendFrames = 61; }), "blendFrames");
	refused(mesh, with([](ClothSettings& s) { s.Colliders.emplace_back().Radius = 0.0f; }), "radius");
	refused(
		mesh, with([](ClothSettings& s) {
			const glm::quat none(1.0f, 0.0f, 0.0f, 0.0f);
			s.Colliders.emplace_back().Keys = { { 1.0f, {}, none }, { 1.0f, {}, none } };
		}),
		"ascending");
	refused(mesh, with([](ClothSettings& s) { s.PinColor = ClothPinColor{}; }), "vertex colours");
	refused(mesh, with([](ClothSettings& s) { s.PinAbove = std::numeric_limits<float>::quiet_NaN(); }), "pinAbove");
	refused(mesh, with([](ClothSettings& s) { s.Colliders.emplace_back().Rotation = glm::quat(0, 0, 0, 0); }), "unit");
	refused(
		mesh, with([](ClothSettings& s) {
			s.Colliders.emplace_back().Keys = {
				{ 0.0f, {}, glm::quat(std::numeric_limits<float>::infinity(), 0, 0, 0) }
			};
		}),
		"unit");
	// Every number within its range, and years of work.
	refused(
		Sheet(100), with([](ClothSettings& s) {
			s.Substeps = MaxClothSubsteps;
			s.FrameRate = 240.0f;
			s.Warmup = MaxClothWarmup;
		}),
		"vertex steps");

	MeshData flat = mesh;
	for (glm::vec3& position : flat.Positions)
	{
		position = glm::vec3(0.0f);
	}
	refused(flat, ClothSettings{}, "triangle");
}

TEST_CASE("Animation: cloth is pinned by vertex colour")
{
	MeshData mesh = Sheet(4);
	mesh.Colors.assign(mesh.Positions.size(), glm::vec4(1.0f));
	for (size_t vertex = 0; vertex < 3; ++vertex)
	{
		mesh.Colors[vertex] = glm::vec4(0.95f, 0.05f, 0.0f, 1.0f);
	}
	ClothSettings settings;
	settings.Frames = 2;
	settings.PinColor = ClothPinColor{};
	CHECK(Bake(mesh, settings).PinnedCount == 3);
}
