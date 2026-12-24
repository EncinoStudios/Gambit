#include <doctest/doctest.h>

#include "Animation/AnimationTestSupport.h"
#include "Renderer/RenderFixture.h"
#include "TestUtils/Golden.h"
#include "TestUtils/GpuTest.h"

#include "Gambit/Animation/PoseMath.h"
#include "Gambit/Math/Random.h"
#include "Gambit/Renderer/MeshFactory.h"
#include "Gambit/Renderer/MeshUtils.h"
#include "Gambit/Renderer/Model.h"
#include "Gambit/Renderer/Passes/MorphPass.h"
#include "Gambit/Renderer/RenderResources.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr uint32_t Size = 256;

	// The reference: the targets applied to the mesh here, as Morph.comp is to do it.
	MeshData Deform(const MeshData& mesh, std::span<const float> weights)
	{
		MeshData result = mesh;
		result.Morphs.clear();
		result.MorphWeights.clear();
		bool normals = false;
		for (size_t index = 0; index < mesh.Morphs.size(); ++index)
		{
			const MorphTarget& target = mesh.Morphs[index];
			const float weight = weights[index];
			normals = normals || (weight != 0.0f && (!target.Normals.empty() || !target.Tangents.empty()));
			for (size_t entry = 0; entry < target.Vertices.size(); ++entry)
			{
				const uint32_t vertex = target.Vertices[entry];
				result.Positions[vertex] += weight * target.Positions[entry];
				if (!target.Normals.empty())
				{
					result.Normals[vertex] += weight * target.Normals[entry];
				}
				if (!target.Tangents.empty())
				{
					result.Tangents[vertex] += glm::vec4(weight * target.Tangents[entry], 0.0f);
				}
			}
		}
		const auto unit = [](const glm::vec3& value, const glm::vec3& base) {
			return glm::dot(value, value) > 1e-12f ? glm::normalize(value) : base;
		};
		for (size_t vertex = 0; normals && vertex < result.Positions.size(); ++vertex)
		{
			result.Normals[vertex] = unit(result.Normals[vertex], mesh.Normals[vertex]);
			if (!result.Tangents.empty())
			{
				result.Tangents[vertex] = glm::vec4(
					unit(glm::vec3(result.Tangents[vertex]), glm::vec3(mesh.Tangents[vertex])),
					mesh.Tangents[vertex].w);
			}
		}
		return result;
	}

	// The vertices where the joints put them, as an ordinary mesh.
	MeshData SkinOnCpu(MeshData data, std::span<const glm::mat4> model)
	{
		for (size_t vertex = 0; vertex < data.Positions.size(); ++vertex)
		{
			glm::mat4 skin(0.0f);
			for (int i = 0; i < 4; ++i)
			{
				const size_t joint = data.Joints[vertex][i];
				skin += data.Weights[vertex][i] * (model[joint] * data.Skin->InverseBind[joint]);
			}
			data.Positions[vertex] = glm::vec3(skin * glm::vec4(data.Positions[vertex], 1.0f));
			data.Normals[vertex] = glm::normalize(glm::transpose(glm::inverse(glm::mat3(skin))) * data.Normals[vertex]);
			if (!data.Tangents.empty())
			{
				data.Tangents[vertex] = glm::vec4(
					glm::normalize(glm::mat3(skin) * glm::vec3(data.Tangents[vertex])), data.Tangents[vertex].w);
			}
		}
		data.Skin.reset();
		data.Joints.clear();
		data.Weights.clear();
		return data;
	}

	// A sphere with a sparse target of everything, a dense one of positions, and one that cancels a normal.
	MeshData MorphedSphere()
	{
		MeshData mesh = MeshFactory::CreateSphere(0.5f, 24, 12);
		REQUIRE(!mesh.Tangents.empty());
		Random random(9);
		const auto offset = [&random](float size) {
			return glm::vec3(
				random.RangeFloat(-size, size), random.RangeFloat(-size, size), random.RangeFloat(-size, size));
		};
		MorphTarget sparse;
		sparse.Name = "Sparse";
		for (uint32_t vertex = 1; vertex < mesh.Positions.size(); vertex += 3)
		{
			sparse.Vertices.push_back(vertex);
			sparse.Positions.push_back(offset(0.2f));
			sparse.Normals.push_back(offset(0.5f));
			sparse.Tangents.push_back(offset(0.5f));
		}
		MorphTarget dense;
		dense.Name = "Dense";
		for (uint32_t vertex = 0; vertex < mesh.Positions.size(); ++vertex)
		{
			dense.Vertices.push_back(vertex);
			dense.Positions.push_back(offset(0.1f));
		}
		MorphTarget cancel;
		cancel.Name = "Cancel";
		cancel.Vertices = { 0 };
		cancel.Positions = { glm::vec3(0.0f, 0.25f, 0.0f) };
		cancel.Normals = { -mesh.Normals[0] };
		mesh.Morphs = { sparse, dense, cancel };
		mesh.MorphWeights = { 0.0f, 0.0f, 0.0f };
		return mesh;
	}

	struct Streams
	{
		std::vector<glm::vec3> Positions;
		std::vector<Gpu::VertexAttributes> Attributes;
	};

	template<typename T>
	std::vector<T> ReadVertices(GraphicsDevice& device, nvrhi::IBuffer* buffer, size_t count)
	{
		const Result<Buffer> bytes = device.ReadbackBuffer(buffer, 0, count * sizeof(T));
		REQUIRE(bytes.HasValue());
		std::vector<T> values(count);
		std::memcpy(values.data(), bytes->Data(), count * sizeof(T));
		return values;
	}

	// Runs the pass on its own command list and reads what it wrote.
	Streams
	Run(GraphicsDevice& device, MorphPass& pass, const MorphInstance& instance, const GpuMesh& mesh,
	    std::span<const float> weights, uint32_t expectedDeformed = 1)
	{
		pass.BeginRender();
		const Result<MorphStreams> streams = pass.Add(instance, mesh, weights);
		REQUIRE(streams.HasValue());
		const nvrhi::CommandListHandle commandList = device.GetNvrhiDevice()->createCommandList();
		commandList->open();
		const Result<void> recorded = pass.Record(*commandList);
		const std::string problem = recorded.HasValue() ? std::string() : recorded.GetError().Message;
		REQUIRE_MESSAGE(recorded.HasValue(), problem);
		commandList->close();
		device.GetNvrhiDevice()->executeCommandList(commandList);
		CHECK(pass.Commit() == expectedDeformed);
		return { ReadVertices<glm::vec3>(device, streams->Positions, mesh.VertexCount),
			     ReadVertices<Gpu::VertexAttributes>(device, streams->Attributes, mesh.VertexCount) };
	}

	void CheckStreams(const Streams& streams, const MeshData& expected)
	{
		size_t wrong = 0;
		for (size_t vertex = 0; vertex < expected.Positions.size(); ++vertex)
		{
			const Gpu::VertexAttributes& attributes = streams.Attributes[vertex];
			const bool same = glm::distance(streams.Positions[vertex], expected.Positions[vertex]) < 1e-5f
				&& glm::distance(attributes.Normal, expected.Normals[vertex]) < 1e-4f
				&& glm::distance(attributes.Tangent, expected.Tangents[vertex]) < 1e-4f
				&& attributes.UV0 == expected.UV0[vertex];
			wrong += same ? 0 : 1;
		}
		CHECK(wrong == 0);
	}

	// The morph model: the two faces and the pillar as they are drawn, on a ground plane under a sun.
	struct MorphPicture
	{
		RenderFixture Fixture;
		RenderScene Scene;
		RenderView View;
		Ref<Model> Source;
		Ref<Skeleton> Rig;
		AssetHandle FaceMesh;
		AssetHandle PillarMesh;
		AssetHandle Paint;

		explicit MorphPicture(GraphicsDevice& device)
			: Fixture(device, Size, Size)
		{
			Fixture.Project.CopyTestAsset("Models/Morph.glb", "Assets/Morph.glb");
			Fixture.Project.Assets.Scan();
			const AssetHandle model = Fixture.Project.Assets.GetHandle("Assets/Morph.glb");
			Source = Fixture.Project.Assets.GetAsset<Model>(model);
			REQUIRE(Source != nullptr);
			for (const AssetRecord& record : Fixture.Project.Assets.GetRegistry().ListSubAssets(model))
			{
				if (record.SubAssetKey == "Mesh/Face")
				{
					FaceMesh = record.Handle;
				}
				else if (record.SubAssetKey == "Mesh/Pillar")
				{
					PillarMesh = record.Handle;
				}
				else if (record.Type == AssetType::Skeleton)
				{
					Rig = Fixture.Project.Assets.GetAsset<Skeleton>(record.Handle);
				}
			}
			REQUIRE((Mesh(FaceMesh) != nullptr && Mesh(PillarMesh) != nullptr && Rig != nullptr));

			MaterialData paint;
			paint.BaseColor = glm::vec4(0.8f, 0.6f, 0.3f, 1.0f);
			paint.Roughness = 0.9f;
			Paint = Fixture.AddMaterial(paint);
			Scene.Rendering.Tonemap = Tonemapper::None;
			Scene.DirectionalLights.push_back(MakeSun(glm::vec3(-0.6f, -0.7f, -0.5f), 2.5f));
			Scene.Environment = Fixture.AmbientSky(0.25f);
			CameraComponent camera;
			camera.Near = 0.1f;
			camera.Far = 30.0f;
			camera.VerticalFOV = 45.0f;
			View = MakeView(glm::vec3(1.0f, 1.3f, 4.2f), glm::vec3(0.0f, 0.55f, 0.0f), camera, 1.0f);
			Clear();
		}

		[[nodiscard]] Ref<MeshSource> Mesh(AssetHandle handle)
		{
			return Fixture.Project.Assets.GetAsset<MeshSource>(handle);
		}

		// Only the ground.
		void Clear()
		{
			Scene.DrawItems.clear();
			Scene.Poses.clear();
			Scene.DrawItems.push_back(MakeDraw(
				MeshFactory::GetHandle(PrimitiveMesh::Plane), Place(glm::vec3(0.0f, -0.55f, 0.0f), 8.0f), { Paint }));
		}

		RenderDrawItem& Draw(AssetHandle mesh, const glm::mat4& transform, const std::vector<float>& weights)
		{
			RenderDrawItem item = MakeDraw(mesh, transform, { Paint });
			item.Entity = UUID(0x100 + Scene.DrawItems.size());
			item.MorphPrevious = item.MorphCurrent = weights;
			Scene.DrawItems.push_back(std::move(item));
			return Scene.DrawItems.back();
		}

		[[nodiscard]] static glm::mat4 FaceAt(float x) { return Place(glm::vec3(x, 0.0f, 0.0f)); }
		// The pillar's vertices are bound around x = -1.5.
		[[nodiscard]] static glm::mat4 PillarTransform() { return Place(glm::vec3(0.4f, -0.55f, 0.0f)); }

		// The pillar with its upper joint turned.
		std::vector<JointPose> Bent(float degrees) const
		{
			std::vector<JointPose> pose = Rig->GetRestPose();
			pose[*Rig->FindJoint("Tip")].Rotation = Turned(glm::vec3(0.0f, 0.0f, 1.0f), degrees);
			return pose;
		}

		void DrawPillar(const std::vector<float>& weights, const std::vector<JointPose>& joints)
		{
			RenderPose pose;
			pose.Skeleton = Rig->GetHandle();
			pose.Transform.Previous = pose.Transform.Current = PillarTransform();
			pose.Previous = pose.Current = joints;
			Scene.Poses = { std::move(pose) };
			Draw(PillarMesh, PillarTransform(), weights).Pose = 0;
		}

		// An ordinary mesh with the vertices that the GPU is to compute.
		void DrawReference(const MeshData& data, const glm::mat4& transform)
		{
			const AssetHandle handle(Fixture.NextHandle++);
			Fixture.Project.Assets.RegisterBuiltinAsset(
				handle, AssetType::Mesh, std::format("Test/{}", handle.ToString()),
				[data] { return Ref<Asset>(CreateRef<MeshSource>(data)); });
			Scene.DrawItems.push_back(MakeDraw(handle, transform, { Paint }));
		}

		void DrawPillarReference(std::span<const float> weights, const std::vector<JointPose>& joints)
		{
			std::vector<glm::mat4> model(joints.size());
			ComputeModelMatrices(*Rig, joints, model);
			DrawReference(SkinOnCpu(Deform(Mesh(PillarMesh)->GetData(), weights), model), PillarTransform());
		}

		Image Render(uint32_t* deformed = nullptr, float alpha = 1.0f)
		{
			const SceneRenderStats stats = Fixture.Render(Scene, View, alpha);
			if (deformed != nullptr)
			{
				*deformed = stats.DeformedMeshes;
			}
			return ReadBack(Fixture.Renderer.GetDevice(), Fixture.Target);
		}

		uint32_t Deformed() { return Fixture.Render(Scene, View).DeformedMeshes; }
	};

	// How many pixels differ by more than two 8-bit levels in any channel.
	size_t CountDifferences(const Image& a, const Image& b)
	{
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
	}
}

TEST_CASE("Animation: the morph pass computes what the targets add up to" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RendererProject project;
	RenderResources resources(device, project.Assets);
	const MeshData data = MorphedSphere();
	const Result<GpuMesh> mesh = resources.CreateMesh(data, "Morphed sphere");
	REQUIRE(mesh.HasValue());
	MorphPass pass(device);
	const MorphInstance instance{ UUID(1), AssetHandle(2), 0 };

	// Weights beyond 0 to 1 and negative ones; the third target takes the whole normal of a vertex away.
	const std::array weights = { 1.5f, -0.75f, 1.0f };
	const MeshData expected = Deform(data, weights);
	CHECK(expected.Normals[0] == data.Normals[0]);
	CheckStreams(Run(device, pass, instance, *mesh, weights), expected);
	// The same weights again: nothing to do, and the streams still hold the result.
	CheckStreams(Run(device, pass, instance, *mesh, weights, 0), expected);
	// Other weights start from the mesh, not from the last result.
	const std::array others = { 0.0f, 0.5f, 0.0f };
	CheckStreams(Run(device, pass, instance, *mesh, others), Deform(data, others));
	CHECK(pass.GetInstanceCount() == 1);

	// A mesh uploaded anew (a reimport) is deformed anew, also with the same weights.
	MeshData moved = data;
	moved.Positions[5].x += 1.0f;
	const Result<GpuMesh> reloaded = resources.CreateMesh(moved, "Morphed sphere, reloaded");
	REQUIRE(reloaded.HasValue());
	CheckStreams(Run(device, pass, instance, *reloaded, others), Deform(moved, others));

	// An instance nobody adds any more is released.
	for (uint64_t render = 0; render <= MorphPass::IdleRendersBeforeRelease; ++render)
	{
		pass.BeginRender();
	}
	CHECK(pass.GetInstanceCount() == 0);
}

TEST_CASE("Animation: a morph target stored sparsely deforms as the dense one does" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RendererProject project;
	RenderResources resources(device, project.Assets);
	MeshData sparse = MorphedSphere();
	sparse.Morphs.resize(1);
	sparse.MorphWeights.resize(1);
	MeshData dense = sparse;
	MorphTarget& all = dense.Morphs[0];
	all = MorphTarget{ "Sparse", {}, {}, {}, {}, {} };
	all.Vertices.resize(dense.Positions.size());
	all.Positions.resize(dense.Positions.size(), glm::vec3(0.0f));
	all.Normals = all.Tangents = all.Positions;
	for (uint32_t vertex = 0; vertex < all.Vertices.size(); ++vertex)
	{
		all.Vertices[vertex] = vertex;
	}
	const MorphTarget& listed = sparse.Morphs[0];
	for (size_t entry = 0; entry < listed.Vertices.size(); ++entry)
	{
		all.Positions[listed.Vertices[entry]] = listed.Positions[entry];
		all.Normals[listed.Vertices[entry]] = listed.Normals[entry];
		all.Tangents[listed.Vertices[entry]] = listed.Tangents[entry];
	}

	const std::array weights = { 0.8f };
	MorphPass pass(device);
	const Result<GpuMesh> first = resources.CreateMesh(sparse, "Sparse");
	const Result<GpuMesh> second = resources.CreateMesh(dense, "Dense");
	REQUIRE((first.HasValue() && second.HasValue()));
	const Streams a = Run(device, pass, { UUID(1), AssetHandle(2), 0 }, *first, weights);
	const Streams b = Run(device, pass, { UUID(3), AssetHandle(4), 0 }, *second, weights);
	CHECK(a.Positions == b.Positions);
	CHECK(
		std::memcmp(a.Attributes.data(), b.Attributes.data(), a.Attributes.size() * sizeof(Gpu::VertexAttributes))
		== 0);
}

TEST_CASE("Animation: the GPU draws a morphed mesh as the CPU would, shadows included" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	MorphPicture picture(device);
	const std::vector<float> face = { 1.0f, 0.4f, 1.0f };
	const std::vector<float> swell = { 1.0f };
	const std::vector<JointPose> bent = picture.Bent(50.0f);

	picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(0.6f), face);
	picture.DrawPillar(swell, bent);
	const Image gpu = picture.Render();
	picture.Clear();
	picture.DrawReference(Deform(picture.Mesh(picture.FaceMesh)->GetData(), face), MorphPicture::FaceAt(0.6f));
	picture.DrawPillarReference(swell, bent);
	const Image cpu = picture.Render();
	CHECK(CountDifferences(gpu, cpu) <= 20);

	// The targets matter, to the face and to the skinned pillar.
	picture.Clear();
	picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(0.6f), {});
	picture.DrawPillar(swell, bent);
	CHECK(CountDifferences(picture.Render(), cpu) > 300);
	picture.Clear();
	picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(0.6f), face);
	picture.DrawPillar({ 0.0f }, bent);
	CHECK(CountDifferences(picture.Render(), cpu) > 300);
}

TEST_CASE("Animation: morph weights interpolate between two ticks" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	MorphPicture picture(device);
	RenderDrawItem& item = picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(0.0f), { 1.0f, 1.0f, 0.0f });
	item.MorphPrevious = { 0.0f, -1.0f };
	const Image between = picture.Render(nullptr, 0.25f);
	picture.Clear();
	picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(0.0f), { 0.25f, -0.5f, 0.0f });
	CHECK(CountDifferences(between, picture.Render()) == 0);
}

TEST_CASE(
	"Animation: weights a draw does not give are the mesh's, and a mesh at 0 is drawn as it is"
	* doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	MorphPicture picture(device);
	uint32_t deformed = 1;
	picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(0.0f), {});
	const Image none = picture.Render(&deformed);
	CHECK(deformed == 0);
	picture.Clear();
	picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(0.0f), { 0.0f, 0.0f, 0.0f, 7.0f });
	CHECK(CountDifferences(picture.Render(&deformed), none) == 0);
	CHECK(deformed == 0);
	picture.Clear();
	MeshData rest = picture.Mesh(picture.FaceMesh)->GetData();
	rest.Morphs.clear();
	rest.MorphWeights.clear();
	picture.DrawReference(rest, MorphPicture::FaceAt(0.0f));
	CHECK(CountDifferences(picture.Render(), none) == 0);

	// A model drawn whole has the weights its nodes start with: the twin bulges.
	picture.Clear();
	RenderDrawItem whole;
	whole.Entity = UUID(0x200);
	whole.Mesh = picture.Fixture.Project.Assets.GetHandle("Assets/Morph.glb");
	picture.Scene.DrawItems.push_back(whole);
	const Image model = picture.Render(&deformed);
	CHECK(deformed == 1);
	picture.Clear();
	picture.Scene.DrawItems.push_back(whole);
	CHECK(CountDifferences(picture.Render(&deformed), model) == 0);
	CHECK(deformed == 0);
}

TEST_CASE("Animation: a morphed mesh is deformed once for all views, and only when drawn" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	MorphPicture picture(device);
	const std::vector<float> bulge = { 1.0f, 0.0f, 0.0f };
	picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(-0.6f), bulge);
	picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(0.6f), { 0.0f, 1.0f, 0.0f });
	uint32_t deformed = 0;
	const Image both = picture.Render(&deformed);
	CHECK(deformed == 2); // one mesh, two entities with weights of their own
	CHECK(picture.Deformed() == 0);
	const RenderView front = picture.View;
	CameraComponent camera;
	camera.VerticalFOV = 45.0f;
	picture.View = MakeView(glm::vec3(-1.0f, 1.0f, 3.0f), glm::vec3(0.0f), camera, 1.0f);
	CHECK(picture.Deformed() == 0); // another view draws the same streams
	picture.View = front;
	CHECK(CountDifferences(picture.Render(), both) == 0);

	picture.Scene.DrawItems[1].MorphPrevious = picture.Scene.DrawItems[1].MorphCurrent = { 0.5f, 0.0f, 0.0f };
	CHECK(picture.Deformed() == 1);

	// Behind the camera and casting no shadow: not drawn, so not deformed.
	picture.Clear();
	RenderDrawItem& behind = picture.Draw(picture.FaceMesh, Place(glm::vec3(1.0f, 1.0f, 40.0f)), bulge);
	behind.CastShadows = false;
	CHECK(picture.Deformed() == 0);
	// Out of view but casting into it: deformed for the shadow map.
	picture.Clear();
	picture.Draw(picture.FaceMesh, Place(glm::vec3(3.2f, 2.0f, 0.0f)), bulge);
	const SceneRenderStats stats = picture.Fixture.Render(picture.Scene, picture.View);
	CHECK(stats.CulledDraws == 1);
	CHECK(stats.DeformedMeshes == 1);
}

TEST_CASE("Animation: a morphed mesh is culled by where its targets put it" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	MorphPicture picture(device);
	MeshData data = picture.Mesh(picture.FaceMesh)->GetData();
	MorphTarget& away = data.Morphs[1];
	for (glm::vec3& delta : away.Positions)
	{
		delta = glm::vec3(20.0f, 0.0f, 0.0f);
	}
	away.Vertices.resize(data.Positions.size());
	away.Positions.resize(data.Positions.size(), glm::vec3(20.0f, 0.0f, 0.0f));
	for (uint32_t vertex = 0; vertex < away.Vertices.size(); ++vertex)
	{
		away.Vertices[vertex] = vertex;
	}
	const AssetHandle handle(0x7100);
	picture.Fixture.Project.Assets.RegisterBuiltinAsset(
		handle, AssetType::Mesh, "Test/Far", [data] { return Ref<Asset>(CreateRef<MeshSource>(data)); });

	// The mesh as it is stands far out of view; at weight 1 its target brings it back.
	picture.Draw(handle, MorphPicture::FaceAt(-20.0f), { 0.0f, 1.0f, 0.0f }).CastShadows = false;
	const SceneRenderStats stats = picture.Fixture.Render(picture.Scene, picture.View);
	CHECK(stats.CulledDraws == 0);
	const Image brought = ReadBack(picture.Fixture.Renderer.GetDevice(), picture.Fixture.Target);
	picture.Clear();
	CHECK(CountDifferences(picture.Render(), brought) > 300);
}

TEST_CASE("Animation: weights that are no numbers are the mesh's own and spoil nothing" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	MorphPicture picture(device);
	const float none = std::numeric_limits<float>::quiet_NaN();
	const float endless = std::numeric_limits<float>::infinity();
	const auto draw = [&picture](const std::vector<float>& weights) {
		picture.Clear();
		picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(-0.6f), weights);
		// Its neighbour, whose shadow falls on the same ground.
		picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(0.6f), { 1.0f, 0.0f, 0.0f });
	};
	draw({ 0.0f, 0.5f, 0.0f });
	const Image expected = picture.Render();
	for (const float bad : { none, endless, -endless })
	{
		draw({ bad, 0.5f, bad });
		CHECK(CountDifferences(picture.Render(), expected) == 0);
		CHECK(picture.Deformed() == 0); // equal weights: not deformed again in every frame
	}
	// Interpolated from nothing.
	draw({ 0.0f, 0.5f, 0.0f });
	picture.Scene.DrawItems[1].MorphPrevious = { none, 0.5f, endless };
	CHECK(CountDifferences(picture.Render(nullptr, 0.5f), expected) == 0);
}

TEST_CASE(
	"Animation: a mesh whose morph targets are more than a shader can see is drawn without them"
	* doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	const size_t visible = device.GetInfo().Limits.MaxStorageBufferRange / sizeof(Gpu::MorphDelta);
	REQUIRE(visible > 0);
	if (visible > 4'000'000)
	{
		return; // gigabytes: more than a test should ask for
	}
	MorphPicture picture(device);
	MeshData data = picture.Mesh(picture.FaceMesh)->GetData();
	data.Morphs.clear();
	data.MorphWeights.clear();
	picture.DrawReference(data, MorphPicture::FaceAt(0.0f));
	const Image still = picture.Render();

	MorphTarget target;
	target.Vertices.resize(data.Positions.size());
	std::iota(target.Vertices.begin(), target.Vertices.end(), 0u);
	target.Positions.assign(data.Positions.size(), glm::vec3(0.0f, 0.2f, 0.0f));
	data.Morphs.assign(visible / data.Positions.size() + 1, target);
	for (size_t index = 0; index < data.Morphs.size(); ++index)
	{
		data.Morphs[index].Name = std::format("Target {}", index);
	}
	data.MorphWeights.assign(data.Morphs.size(), 0.0f);
	data.MorphWeights.back() = 1.0f;
	picture.Clear();
	picture.DrawReference(data, MorphPicture::FaceAt(0.0f));
	uint32_t deformed = 1;
	CHECK(CountDifferences(picture.Render(&deformed), still) == 0);
	CHECK(deformed == 0);
}

TEST_CASE("Animation: the bounds of a morphed mesh hold every vertex, skinned or not")
{
	const MeshData data = MorphedSphere();
	const MeshSource source(data);
	Random random(17);
	for (int round = 0; round < 50; ++round)
	{
		std::array<float, 3> weights{};
		AABB moved{ glm::vec3(0.0f), glm::vec3(0.0f) };
		for (size_t target = 0; target < weights.size(); ++target)
		{
			weights[target] = random.RangeFloat(-2.0f, 2.0f);
			MeshUtils::AddMorphOffset(moved, source.GetMorphs()[target].Bounds, weights[target]);
		}
		const MeshData deformed = Deform(data, weights);
		const AABB bounds{ source.GetBounds().Min + moved.Min - 1e-5f, source.GetBounds().Max + moved.Max + 1e-5f };
		for (const glm::vec3& position : deformed.Positions)
		{
			REQUIRE(bounds.Contains(position));
		}

		// Skinned: every joint's box grows by as much. One joint holds everything here.
		MeshSkin skin;
		skin.InverseBind = { glm::mat4(1.0f) };
		skin.JointBounds = { source.GetBounds() };
		const std::array joints = { Place(
			glm::vec3(1.0f, 2.0f, 3.0f), 2.0f, Turned(glm::vec3(0.0f, 1.0f, 0.0f), 37.0f)) };
		const AABB posed = MeshUtils::ComputePosedBounds(skin, joints, moved);
		for (const glm::vec3& position : deformed.Positions)
		{
			const glm::vec3 placed(joints[0] * glm::vec4(position, 1.0f));
			REQUIRE(AABB{ posed.Min - 1e-4f, posed.Max + 1e-4f }.Contains(placed));
		}
	}
}

TEST_CASE("Animation: morphed meshes match their golden image" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	MorphPicture picture(device);
	picture.Draw(picture.FaceMesh, MorphPicture::FaceAt(0.2f), { 1.0f, 0.0f, 1.0f });
	picture.Draw(picture.FaceMesh, Place(glm::vec3(0.5f, 1.3f, -0.4f)), { 0.0f, 1.0f, 0.0f });
	picture.DrawPillar({ 1.5f }, picture.Bent(45.0f));
	static_cast<void>(picture.Render());
	CheckGoldenTexture(device, picture.Fixture.Target, "MorphedMeshes");
}
