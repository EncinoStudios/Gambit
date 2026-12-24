#include <doctest/doctest.h>

#include "Renderer/RenderFixture.h"
#include "TestUtils/Golden.h"
#include "TestUtils/GpuTest.h"

#include "Gambit/Animation/ClothBaker.h"
#include "Gambit/Renderer/MeshFactory.h"
#include "Gambit/Renderer/Passes/MorphPass.h"
#include "Gambit/Renderer/RenderResources.h"
#include "Gambit/Renderer/VertexCache.h"

#include <array>
#include <cstring>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr uint32_t Size = 256;

	// A sphere in which vertex i comes from source vertex n - 1 - i, the last two sharing one.
	MeshData ShuffledSphere()
	{
		MeshData mesh = MeshFactory::CreateSphere(0.5f, 24, 12);
		REQUIRE(!mesh.Tangents.empty());
		const auto count = static_cast<uint32_t>(mesh.Positions.size());
		mesh.SourceVertexCount = count - 1;
		for (uint32_t vertex = 0; vertex < count; ++vertex)
		{
			mesh.SourceVertices.push_back(count - 1 - std::max(vertex, 1u));
		}
		return mesh;
	}

	// Four frames in which the sphere turns, swells and moves to the side.
	Ref<VertexCache> TurningSphere(const MeshData& mesh, const glm::vec3& offset = glm::vec3(0.0f))
	{
		constexpr uint32_t Frames = 4;
		const uint32_t count = mesh.SourceVertexCount;
		std::vector<glm::vec3> positions(size_t{ count } * Frames);
		std::vector<glm::vec3> normals(positions.size());
		for (uint32_t frame = 0; frame < Frames; ++frame)
		{
			const glm::quat turn = glm::angleAxis(0.6f * static_cast<float>(frame), glm::normalize(glm::vec3(1, 2, 3)));
			const float swell = 1.0f + 0.2f * static_cast<float>(frame);
			for (size_t vertex = 0; vertex < mesh.Positions.size(); ++vertex)
			{
				const size_t at = size_t{ frame } * count + mesh.GetSourceVertex(vertex);
				positions[at] = turn * (mesh.Positions[vertex] * swell) + offset
					+ glm::vec3(0.1f * static_cast<float>(frame), 0.0f, 0.0f);
				// The last frame points the normals the other way, so that a tangent meets the opposite case.
				normals[at] = frame == 3 ? -mesh.Normals[vertex] : turn * mesh.Normals[vertex];
			}
		}
		const Result<std::vector<std::byte>> file = EncodeVertexCache(count, 10.0f, positions, normals);
		REQUIRE(file.HasValue());
		const Result<Ref<VertexCache>> cache = VertexCache::Parse(*file);
		REQUIRE(cache.HasValue());
		return *cache;
	}

	// The reference: what VertexCache.comp is to compute, computed here.
	MeshData Play(const MeshData& mesh, const VertexCache& cache, const VertexCacheSample& sample)
	{
		VertexCacheFrame from;
		VertexCacheFrame to;
		cache.DecodeFrame(sample.From, from);
		cache.DecodeFrame(sample.To, to);
		MeshData result = mesh;
		for (size_t vertex = 0; vertex < mesh.Positions.size(); ++vertex)
		{
			const uint32_t source = mesh.GetSourceVertex(vertex);
			result.Positions[vertex] = glm::mix(from.GetPosition(source), to.GetPosition(source), sample.Blend);
			const glm::vec3 first = from.GetNormal(source);
			const glm::vec3 mixed = glm::mix(first, to.GetNormal(source), sample.Blend);
			const glm::vec3 normal = glm::dot(mixed, mixed) > 1e-12f ? glm::normalize(mixed) : first;
			result.Normals[vertex] = normal;
			const glm::vec3 base = mesh.Normals[vertex];
			if (glm::dot(base, normal) > -0.999f)
			{
				result.Tangents[vertex] =
					glm::vec4(glm::quat(base, normal) * glm::vec3(mesh.Tangents[vertex]), mesh.Tangents[vertex].w);
			}
		}
		result.SourceVertices.clear();
		result.SourceVertexCount = 0;
		return result;
	}

	template<typename T>
	std::vector<T> ReadVertices(GraphicsDevice& device, nvrhi::IBuffer* buffer, size_t count)
	{
		const Result<Buffer> bytes = device.ReadbackBuffer(buffer, 0, count * sizeof(T));
		REQUIRE(bytes.HasValue());
		std::vector<T> values(count);
		std::memcpy(values.data(), bytes->Data(), count * sizeof(T));
		return values;
	}

	// Records and submits what was added to the pass and reads what one instance has.
	void Submit(GraphicsDevice& device, MorphPass& pass, uint32_t expectedDeformed)
	{
		const nvrhi::CommandListHandle commandList = device.GetNvrhiDevice()->createCommandList();
		commandList->open();
		const Result<void> recorded = pass.Record(*commandList);
		const std::string problem = recorded.HasValue() ? std::string() : recorded.GetError().Message;
		REQUIRE_MESSAGE(recorded.HasValue(), problem);
		commandList->close();
		device.GetNvrhiDevice()->executeCommandList(commandList);
		CHECK(pass.Commit() == expectedDeformed);
	}

	void CheckStreams(GraphicsDevice& device, const MorphStreams& streams, const MeshData& expected)
	{
		const size_t count = expected.Positions.size();
		const auto positions = ReadVertices<glm::vec3>(device, streams.Positions, count);
		const auto attributes = ReadVertices<Gpu::VertexAttributes>(device, streams.Attributes, count);
		float position = 0.0f;
		float normal = 0.0f;
		float tangent = 0.0f;
		size_t changed = 0;
		for (size_t vertex = 0; vertex < count; ++vertex)
		{
			position = std::max(position, glm::distance(positions[vertex], expected.Positions[vertex]));
			normal = std::max(normal, glm::distance(attributes[vertex].Normal, expected.Normals[vertex]));
			tangent = std::max(tangent, glm::distance(attributes[vertex].Tangent, expected.Tangents[vertex]));
			changed += attributes[vertex].UV0 == expected.UV0[vertex] ? 0 : 1;
		}
		CHECK(position < 1e-5f);
		CHECK(normal < 1e-4f);
		CHECK(tangent < 1e-3f);
		CHECK(changed == 0);
	}
}

TEST_CASE("Renderer: the compute pass decodes and interpolates a vertex cache" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RendererProject project;
	RenderResources resources(device, project.Assets);
	const MeshData data = ShuffledSphere();
	const Result<GpuMesh> mesh = resources.CreateMesh(data, "Cached sphere");
	REQUIRE(mesh.HasValue());
	const Ref<VertexCache> cache = TurningSphere(data);
	MorphPass pass(device);
	const MorphInstance instance{ UUID(1), AssetHandle(2), 0 };

	// Playing on, jumping, going backwards and around the loop: whatever two frames the slots held.
	const std::array<VertexCacheSample, 7> samples{ {
		{ 0, 1, 0.0f },
		{ 0, 1, 0.75f },
		{ 1, 2, 0.25f },
		{ 3, 0, 0.5f },
		{ 2, 3, 1.0f },
		{ 1, 2, 0.5f },
		{ 3, 3, 0.0f },
	} };
	for (size_t index = 0; index < samples.size(); ++index)
	{
		CAPTURE(index);
		pass.BeginRender();
		const Result<MorphStreams> streams = pass.AddCache(instance, *mesh, cache, samples[index]);
		REQUIRE(streams.HasValue());
		Submit(device, pass, 1);
		CheckStreams(device, *streams, Play(data, *cache, samples[index]));
		// The same sample again costs nothing.
		pass.BeginRender();
		REQUIRE(pass.AddCache(instance, *mesh, cache, samples[index]).HasValue());
		Submit(device, pass, 0);
	}

	// Another cache of the same frames, as after a reload, is played anew.
	const Ref<VertexCache> moved = TurningSphere(data, glm::vec3(0.0f, 2.0f, 0.0f));
	pass.BeginRender();
	const Result<MorphStreams> streams = pass.AddCache(instance, *mesh, moved, samples.back());
	REQUIRE(streams.HasValue());
	Submit(device, pass, 1);
	CheckStreams(device, *streams, Play(data, *moved, samples.back()));
}

TEST_CASE("Renderer: a mesh changes between a vertex cache and its morph targets" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RendererProject project;
	RenderResources resources(device, project.Assets);
	MeshData data = ShuffledSphere();
	MorphTarget lift;
	lift.Name = "Lift";
	lift.Vertices = { 3, 40, 41 };
	lift.Positions = { glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 2.0f) };
	data.Morphs = { lift };
	data.MorphWeights = { 0.0f };
	const Result<GpuMesh> mesh = resources.CreateMesh(data, "Morphed and cached sphere");
	REQUIRE(mesh.HasValue());
	const Ref<VertexCache> cache = TurningSphere(data);
	const VertexCacheSample sample{ 1, 2, 0.25f };
	const MeshData played = Play(data, *cache, sample);
	MeshData morphed = data;
	for (size_t index = 0; index < lift.Vertices.size(); ++index)
	{
		morphed.Positions[lift.Vertices[index]] += 0.5f * lift.Positions[index];
	}

	// One instance and the same sample and weights every time: what the other has left in its streams must not stay.
	MorphPass pass(device);
	const MorphInstance instance{ UUID(1), AssetHandle(2), 0 };
	const std::array<float, 1> weights = { 0.5f };
	for (int turn = 0; turn < 4; ++turn)
	{
		CAPTURE(turn);
		const bool cached = turn % 2 == 0;
		pass.BeginRender();
		const Result<MorphStreams> streams =
			cached ? pass.AddCache(instance, *mesh, cache, sample) : pass.Add(instance, *mesh, weights);
		REQUIRE(streams.HasValue());
		Submit(device, pass, 1);
		CheckStreams(device, *streams, cached ? played : morphed);
	}
}

TEST_CASE(
	"Renderer: a vertex cache is drawn as its frames say, shadows and bounds included" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, Size, Size);
	const MeshData data = ShuffledSphere();
	// Far from where the mesh is: only the bounds of the cache keep it in view.
	const glm::vec3 away(20.0f, 0.3f, 0.0f);
	const Ref<VertexCache> cache = TurningSphere(data, away);
	const auto add = [&fixture](const MeshData& mesh) {
		const AssetHandle handle(fixture.NextHandle++);
		fixture.Project.Assets.RegisterBuiltinAsset(
			handle, AssetType::Mesh, std::format("Test/{}", handle.ToString()),
			[mesh] { return Ref<Asset>(CreateRef<MeshSource>(mesh)); });
		return handle;
	};
	const AssetHandle played(fixture.NextHandle++);
	fixture.Project.Assets.RegisterBuiltinAsset(
		played, AssetType::VertexCache, "Test/Turning", [cache] { return Ref<Asset>(cache); });

	MaterialData paint;
	paint.BaseColor = glm::vec4(0.8f, 0.6f, 0.3f, 1.0f);
	const AssetHandle material = fixture.AddMaterial(paint);
	RenderScene scene;
	scene.Rendering.Tonemap = Tonemapper::None;
	scene.DirectionalLights.push_back(MakeSun(glm::vec3(-0.6f, -0.7f, -0.5f), 2.5f));
	scene.Environment = fixture.AmbientSky(0.25f);
	CameraComponent camera;
	camera.Near = 0.1f;
	camera.Far = 30.0f;
	const RenderView view = MakeView(away + glm::vec3(0.0f, 1.0f, 3.0f), away, camera, 1.0f);
	const RenderDrawItem ground =
		MakeDraw(MeshFactory::GetHandle(PrimitiveMesh::Plane), Place(away + glm::vec3(0, -1, 0), 6.0f), { material });

	const auto draw = [&](const RenderDrawItem& item, float alpha) {
		scene.DrawItems = { ground, item };
		const SceneRenderStats stats = fixture.Render(scene, view, alpha);
		return std::pair(ReadBack(fixture.Renderer.GetDevice(), fixture.Target), stats);
	};
	const auto differences = [](const Image& a, const Image& b) {
		size_t count = 0;
		for (uint32_t y = 0; y < Size; ++y)
		{
			for (uint32_t x = 0; x < Size; ++x)
			{
				const glm::vec4 difference = glm::abs(a.GetPixel(x, y) - b.GetPixel(x, y));
				count += std::max({ difference.r, difference.g, difference.b }) > 2.5f / 255.0f ? 1 : 0;
			}
		}
		return count;
	};

	RenderDrawItem item = MakeDraw(add(data), glm::mat4(1.0f), { material });
	item.Entity = UUID(9);
	// Between two ticks on the two sides of the loop's end: 0.4 s long, from 0.38 s to 0.06 s.
	item.Cache = RenderVertexCache{ played, 0.38, 0.06, true };
	const auto [drawn, stats] = draw(item, 0.5f);
	CHECK(stats.DeformedMeshes == 1);
	CHECK(stats.CulledDraws == 0);
	const VertexCacheSample sample = SampleVertexCache(0.42, 4, 10.0f, true);
	const Image expected = draw(MakeDraw(add(Play(data, *cache, sample)), glm::mat4(1.0f), { material }), 1.0f).first;
	CHECK(differences(drawn, expected) < 20);
	const Image nothing = draw(MakeDraw(add(data), glm::mat4(1.0f), { material }), 1.0f).first;
	CHECK(differences(drawn, nothing) > 1000);

	// A cache that does not fit the mesh is not played.
	MeshData other = MeshFactory::CreateSphere(0.5f, 12, 6);
	RenderDrawItem wrong = MakeDraw(add(other), Place(away), { material });
	wrong.Entity = UUID(10);
	const Image plain = draw(wrong, 1.0f).first;
	wrong.Cache = RenderVertexCache{ played, 0.0, 0.0, true };
	const auto [ignored, ignoredStats] = draw(wrong, 1.0f);
	CHECK(ignoredStats.DeformedMeshes == 0);
	CHECK(differences(plain, ignored) == 0);
}

TEST_CASE("Renderer: golden image of a baked cloth" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RenderFixture fixture(device, Size, Size);
	// A square cloth let fall onto a ball on the floor, as it lies after a second.
	MeshData sheet = MeshFactory::CreatePlane(glm::vec2(1.6f), 24);
	for (glm::vec3& position : sheet.Positions)
	{
		position.y += 0.9f;
	}
	sheet.Bounds.Min.y += 0.9f;
	sheet.Bounds.Max.y += 0.9f;
	for (Submesh& submesh : sheet.Submeshes)
	{
		submesh.Bounds = sheet.Bounds;
	}
	ClothSettings settings;
	settings.Frames = 31;
	settings.Loop = false;
	settings.Warmup = 0.0f;
	ClothCollider floor;
	floor.Shape = ClothColliderShape::Plane;
	ClothCollider ball;
	ball.Position = { 0.0f, 0.4f, 0.0f };
	ball.Radius = 0.4f;
	settings.Colliders = { floor, ball };
	const Result<std::optional<ClothBake>> baked = BakeCloth(sheet, settings);
	REQUIRE((baked.HasValue() && baked->has_value()));
	const Result<std::vector<std::byte>> file =
		EncodeVertexCache((*baked)->VertexCount, settings.FrameRate, (*baked)->Positions, (*baked)->Normals);
	REQUIRE(file.HasValue());
	const Result<Ref<VertexCache>> cache = VertexCache::Parse(*file);
	REQUIRE(cache.HasValue());

	const AssetHandle mesh(fixture.NextHandle++);
	fixture.Project.Assets.RegisterBuiltinAsset(
		mesh, AssetType::Mesh, "Test/Sheet", [sheet] { return Ref<Asset>(CreateRef<MeshSource>(sheet)); });
	const AssetHandle played(fixture.NextHandle++);
	fixture.Project.Assets.RegisterBuiltinAsset(
		played, AssetType::VertexCache, "Test/Draped", [cache = *cache] { return Ref<Asset>(cache); });
	MaterialData cloth;
	cloth.BaseColor = glm::vec4(0.7f, 0.12f, 0.08f, 1.0f);
	cloth.Roughness = 0.85f;
	cloth.DoubleSided = true;
	MaterialData stone;
	stone.BaseColor = glm::vec4(0.55f, 0.55f, 0.55f, 1.0f);

	RenderScene scene;
	scene.Rendering.Tonemap = Tonemapper::None;
	scene.DirectionalLights.push_back(MakeSun(glm::vec3(-0.5f, -0.8f, -0.35f), 2.5f));
	scene.Environment = fixture.AmbientSky(0.3f);
	const AssetHandle grey = fixture.AddMaterial(stone);
	scene.DrawItems.push_back(
		MakeDraw(MeshFactory::GetHandle(PrimitiveMesh::Plane), Place(glm::vec3(0.0f), 4.0f), { grey }));
	RenderDrawItem item = MakeDraw(mesh, glm::mat4(1.0f), { fixture.AddMaterial(cloth) });
	item.Entity = UUID(7);
	item.Cache = RenderVertexCache{ played, 1.0, 1.0, false };
	scene.DrawItems.push_back(item);
	CameraComponent camera;
	camera.Near = 0.1f;
	camera.Far = 20.0f;
	camera.VerticalFOV = 40.0f;
	camera.ClearColor = glm::vec4(0.55f, 0.65f, 0.75f, 1.0f);
	const SceneRenderStats stats =
		fixture.Render(scene, MakeView(glm::vec3(1.6f, 1.6f, 2.3f), glm::vec3(0.0f, 0.3f, 0.0f), camera, 1.0f));
	CHECK(stats.DeformedMeshes == 1);
	CheckGoldenTexture(device, fixture.Target, "ClothOnBall");
}
