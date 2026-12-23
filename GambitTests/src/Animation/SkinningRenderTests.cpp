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
#include "Gambit/Renderer/Systems/RenderExtractionSystem.h"

#include <algorithm>
#include <array>
#include <cmath>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr uint32_t Size = 256;

	// The test rig on a ground plane under a sun, seen from the front, with its body drawn in a pose.
	struct RigPicture
	{
		RenderFixture Fixture;
		RenderScene Scene;
		RenderView View;
		Ref<Skeleton> Rig;
		Ref<MeshSource> Body;
		AssetHandle BodyHandle;
		AssetHandle Paint;

		explicit RigPicture(GraphicsDevice& device)
			: Fixture(device, Size, Size)
		{
			Fixture.Project.CopyTestAsset("Models/Rig.glb", "Assets/Rig.glb");
			Fixture.Project.CopyTestAsset("Models/Rig.ganim", "Assets/Rig.ganim");
			Fixture.Project.Assets.Scan();
			const AssetHandle model = Fixture.Project.Assets.GetHandle("Assets/Rig.glb");
			REQUIRE(Fixture.Project.Assets.GetAsset<Model>(model) != nullptr);
			for (const AssetRecord& record : Fixture.Project.Assets.GetRegistry().ListSubAssets(model))
			{
				if (record.SubAssetKey == "Mesh/Body")
				{
					BodyHandle = record.Handle;
				}
				else if (record.SubAssetKey == "Skeleton/Humanoid")
				{
					Rig = Fixture.Project.Assets.GetAsset<Skeleton>(record.Handle);
				}
			}
			Body = Fixture.Project.Assets.GetAsset<MeshSource>(BodyHandle);
			REQUIRE((Body != nullptr && Rig != nullptr));

			MaterialData paint;
			paint.BaseColor = glm::vec4(0.8f, 0.6f, 0.3f, 1.0f);
			paint.Roughness = 0.9f;
			Paint = Fixture.AddMaterial(paint);
			Scene.Rendering.Tonemap = Tonemapper::None;
			Scene.DirectionalLights.push_back(MakeSun(glm::vec3(-0.5f, -1.0f, -0.6f), 2.5f));
			Scene.Environment = Fixture.AmbientSky(0.25f);
			Scene.DrawItems.push_back(
				MakeDraw(MeshFactory::GetHandle(PrimitiveMesh::Plane), Place(glm::vec3(0.0f), 8.0f), { Paint }));
			CameraComponent camera;
			camera.Near = 0.1f;
			camera.Far = 30.0f;
			camera.VerticalFOV = 45.0f;
			View = MakeView(glm::vec3(0.8f, 1.6f, 3.0f), glm::vec3(0.0f, 0.95f, 0.0f), camera, 1.0f);
		}

		// The joint locals of a clip at a time, over the rest pose.
		std::vector<JointPose> Sample(std::string_view clip, double time)
		{
			Ref<AnimationClip> source;
			const AssetHandle model = Fixture.Project.Assets.GetHandle("Assets/Rig.glb");
			for (const AssetRecord& record : Fixture.Project.Assets.GetRegistry().ListSubAssets(model))
			{
				if (record.SubAssetKey == "AnimationClip/" + std::string(clip))
				{
					source = Fixture.Project.Assets.GetAsset<AnimationClip>(record.Handle);
				}
			}
			REQUIRE(source != nullptr);
			PoseSample sample;
			sample.Reset(Rig->GetJointCount());
			SampleClip(*source, BindJoints(*source, *Rig, Rig->GetHandle()), time, sample);
			std::vector<JointPose> pose = Rig->GetRestPose();
			ApplyLayer(pose, sample, AnimationBlendMode::Override, 1.0f, {});
			return pose;
		}

		// The body skinned by the GPU, at `transform`, between two poses.
		void DrawSkinned(
			const std::vector<JointPose>& previous, const std::vector<JointPose>& current, const glm::mat4& transform)
		{
			RenderPose pose;
			pose.Skeleton = Rig->GetHandle();
			pose.Transform.Previous = pose.Transform.Current = transform;
			pose.Previous = previous;
			pose.Current = current;
			Scene.Poses = { std::move(pose) };
			RenderDrawItem item = MakeDraw(BodyHandle, glm::mat4(1.0f), { Paint, Paint });
			item.Pose = 0;
			Scene.DrawItems.resize(1);
			Scene.DrawItems.push_back(std::move(item));
		}

		// The reference: the same mesh with every vertex skinned here, drawn as an ordinary mesh. Normals by the
		// inverse transpose, where the shader uses the cofactor matrix. `mirrored`: the pose turns the triangles inside
		// out, so their corners go the other way round.
		void DrawSkinnedOnCpu(const std::vector<JointPose>& locals, const glm::mat4& transform, bool mirrored = false)
		{
			std::vector<glm::mat4> model(locals.size());
			ComputeModelMatrices(*Rig, locals, model);
			MeshData data = Body->GetData();
			for (size_t vertex = 0; vertex < data.Positions.size(); ++vertex)
			{
				glm::mat4 skin(0.0f);
				for (int i = 0; i < 4; ++i)
				{
					const size_t joint = data.Joints[vertex][i];
					skin += data.Weights[vertex][i] * (model[joint] * data.Skin->InverseBind[joint]);
				}
				data.Positions[vertex] = glm::vec3(skin * glm::vec4(data.Positions[vertex], 1.0f));
				// Where nothing is left of a triangle its normals are not seen.
				if (glm::determinant(glm::mat3(skin)) != 0.0f)
				{
					data.Normals[vertex] =
						glm::normalize(glm::transpose(glm::inverse(glm::mat3(skin))) * data.Normals[vertex]);
				}
				if (!data.Tangents.empty() && glm::determinant(glm::mat3(skin)) != 0.0f)
				{
					const glm::vec3 tangent = glm::mat3(skin) * glm::vec3(data.Tangents[vertex]);
					data.Tangents[vertex] = glm::vec4(glm::normalize(tangent), data.Tangents[vertex].w);
				}
			}
			for (size_t corner = 0; mirrored && corner < data.Indices.size(); corner += 3)
			{
				std::swap(data.Indices[corner], data.Indices[corner + 1]);
			}
			data.Skin.reset();
			data.Joints.clear();
			data.Weights.clear();
			const AssetHandle handle(Fixture.NextHandle++);
			Fixture.Project.Assets.RegisterBuiltinAsset(
				handle, AssetType::Mesh, std::format("Test/{}", handle.ToString()),
				[data] { return Ref<Asset>(CreateRef<MeshSource>(data)); });
			Scene.Poses.clear();
			Scene.DrawItems.resize(1);
			Scene.DrawItems.push_back(MakeDraw(handle, transform, { Paint, Paint }));
		}

		Image Render(float alpha = 1.0f)
		{
			Fixture.Render(Scene, View, alpha);
			return ReadBack(Fixture.Renderer.GetDevice(), Fixture.Target);
		}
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

TEST_CASE("Animation: GPU skinning draws what skinning on the CPU draws, shadows included" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RigPicture picture(device);
	const std::vector<JointPose> rest = picture.Rig->GetRestPose();
	std::vector<JointPose> pose = picture.Sample("walk", 0.25);
	// A joint scaled unevenly and one mirrored: normals need the cofactor matrix and its sign.
	pose[*picture.Rig->FindJoint("Head")].Scale = glm::vec3(2.0f, 1.0f, 0.5f);
	pose[*picture.Rig->FindJoint("Hand.L")].Scale = glm::vec3(1.0f, -1.0f, 1.0f);
	const glm::mat4 transform = Place(glm::vec3(0.2f, 0.0f, -0.6f), 1.0f, Turned(glm::vec3(0, 1, 0), 30.0f));

	picture.DrawSkinned(pose, pose, transform);
	const Image gpu = picture.Render();
	picture.DrawSkinnedOnCpu(pose, transform);
	const Image cpu = picture.Render();
	CHECK(CountDifferences(gpu, cpu) <= 20);

	// The pose matters: the rest pose looks different.
	picture.DrawSkinned(rest, rest, transform);
	CHECK(CountDifferences(picture.Render(), cpu) > 500);

	// Between two ticks the joints interpolate: halfway, rotations by slerp and the rest linearly.
	std::vector<JointPose> halfway = rest;
	for (size_t joint = 0; joint < halfway.size(); ++joint)
	{
		halfway[joint].Translation = glm::mix(rest[joint].Translation, pose[joint].Translation, 0.5f);
		halfway[joint].Rotation = glm::slerp(rest[joint].Rotation, pose[joint].Rotation, 0.5f);
		halfway[joint].Scale = glm::mix(rest[joint].Scale, pose[joint].Scale, 0.5f);
	}
	picture.DrawSkinned(rest, pose, transform);
	const Image interpolated = picture.Render(0.5f);
	picture.DrawSkinnedOnCpu(halfway, transform);
	CHECK(CountDifferences(interpolated, picture.Render()) <= 20);
}

TEST_CASE("Animation: a pose that mirrors the character shows its outside" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RigPicture picture(device);
	std::vector<JointPose> pose = picture.Sample("walk", 0.25);
	pose[0].Scale.x = -1.0f;
	const glm::mat4 transform = Place(glm::vec3(0.2f, 0.0f, -0.6f), 1.0f, Turned(glm::vec3(0, 1, 0), 30.0f));
	picture.DrawSkinned(pose, pose, transform);
	const Image gpu = picture.Render();
	picture.DrawSkinnedOnCpu(pose, transform, true);
	CHECK(CountDifferences(gpu, picture.Render()) <= 20);

	// Mirrored twice it is as it was.
	const glm::mat4 back = transform * glm::scale(glm::mat4(1.0f), glm::vec3(-1.0f, 1.0f, 1.0f));
	picture.DrawSkinned(pose, pose, back);
	const Image twice = picture.Render();
	picture.DrawSkinnedOnCpu(pose, back, true);
	CHECK(CountDifferences(twice, picture.Render()) <= 20);
}

TEST_CASE("Animation: a limb scaled to nothing is gone, and the rest is as it was" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RigPicture picture(device);
	const glm::mat4 transform = Place(glm::vec3(0.0f, 0.0f, -0.3f));
	std::vector<JointPose> pose = picture.Sample("wave", 0.5);
	picture.DrawSkinned(pose, pose, transform);
	const Image whole = picture.Render();
	for (const char* joint : { "Head", "LowerArm.R" })
	{
		pose[*picture.Rig->FindJoint(joint)].Scale = glm::vec3(0.0f);
	}
	// Pulled out of the upper arm, what is left of the lower one is a spike: its triangles have corners without a
	// normal.
	pose[*picture.Rig->FindJoint("LowerArm.R")].Translation *= 2.0f;
	picture.DrawSkinned(pose, pose, transform);
	const Image gpu = picture.Render();
	picture.DrawSkinnedOnCpu(pose, transform);
	const Image cpu = picture.Render();
	CHECK(CountDifferences(gpu, cpu) <= 20);
	CHECK(CountDifferences(gpu, whole) > 200);

	// The same from close by the spike.
	std::vector<glm::mat4> model(pose.size());
	ComputeModelMatrices(*picture.Rig, pose, model);
	const auto joint = [&](const char* name) { return transform * model[*picture.Rig->FindJoint(name)][3]; };
	const glm::vec3 middle = glm::vec3(glm::mix(joint("UpperArm.R"), joint("LowerArm.R"), 0.8f));
	CameraComponent camera;
	camera.Near = 0.05f;
	camera.Far = 30.0f;
	camera.VerticalFOV = 45.0f;
	picture.View = MakeView(middle + glm::vec3(0.1f, 0.1f, 0.5f), middle, camera, 1.0f);
	const Image closeOnCpu = picture.Render();
	picture.DrawSkinned(pose, pose, transform);
	const Image close = picture.Render();
	CHECK(CountDifferences(close, closeOnCpu) <= 20);
}

TEST_CASE("Animation: a skinned mesh without an animator stands in the rest pose" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RigPicture picture(device);
	// Bound lying on its back, as many exporters do: only the joints put it upright.
	MeshData data = picture.Body->GetData();
	const glm::mat4 fall = glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
	for (size_t vertex = 0; vertex < data.Positions.size(); ++vertex)
	{
		data.Positions[vertex] = glm::vec3(fall * glm::vec4(data.Positions[vertex], 1.0f));
		data.Normals[vertex] = glm::mat3(fall) * data.Normals[vertex];
	}
	for (glm::mat4& matrix : data.Skin->InverseBind)
	{
		matrix = matrix * glm::inverse(fall);
	}
	data.Tangents.clear();
	const AssetHandle lying(picture.Fixture.NextHandle++);
	picture.Fixture.Project.Assets.RegisterBuiltinAsset(
		lying, AssetType::Mesh, "Test/Lying", [data] { return Ref<Asset>(CreateRef<MeshSource>(data)); });

	const glm::mat4 transform = Place(glm::vec3(0.0f, 0.0f, -0.3f));
	picture.Scene.DrawItems.resize(1);
	picture.Scene.DrawItems.push_back(MakeDraw(lying, transform, { picture.Paint, picture.Paint }));
	const Image alone = picture.Render();
	picture.DrawSkinnedOnCpu(picture.Rig->GetRestPose(), transform);
	CHECK(CountDifferences(alone, picture.Render()) <= 20);
}

TEST_CASE("Animation: the bounds of a posed mesh hold every vertex in every pose")
{
	AnimationScene scene;
	const Ref<Skeleton> rig = scene.Project.Assets.GetAsset<Skeleton>(scene.Component().Skeleton);
	const Ref<MeshSource> body = scene.Project.Assets.GetAsset<MeshSource>(scene.Handle("Mesh/Body"));
	REQUIRE((rig != nullptr && body != nullptr));
	const MeshData& data = body->GetData();
	Random random(7);
	const auto vector = [&](float low, float high) {
		return glm::vec3(random.RangeFloat(low, high), random.RangeFloat(low, high), random.RangeFloat(low, high));
	};
	for (int round = 0; round < 50; ++round)
	{
		std::vector<JointPose> pose = rig->GetRestPose();
		for (JointPose& joint : pose)
		{
			joint.Translation += vector(-0.5f, 0.5f);
			joint.Rotation = glm::normalize(glm::quat(random.RangeFloat(0.1f, 1.0f), vector(-1.0f, 1.0f)));
			joint.Scale = vector(-1.5f, 1.5f);
		}
		std::vector<glm::mat4> joints(pose.size());
		ComputeModelMatrices(*rig, pose, joints);
		for (size_t joint = 0; joint < joints.size(); ++joint)
		{
			joints[joint] = joints[joint] * data.Skin->InverseBind[joint];
		}
		AABB bounds = MeshUtils::ComputePosedBounds(*data.Skin, joints);
		const glm::vec3 rounding = 0.0001f * (1.0f + glm::abs(bounds.Min) + glm::abs(bounds.Max));
		bounds.Min -= rounding;
		bounds.Max += rounding;
		size_t outside = 0;
		for (size_t vertex = 0; vertex < data.Positions.size(); ++vertex)
		{
			glm::vec4 position(0.0f);
			for (int i = 0; i < 4; ++i)
			{
				position += data.Weights[vertex][i]
					* (joints[data.Joints[vertex][i]] * glm::vec4(data.Positions[vertex], 1.0f));
			}
			outside += bounds.Contains(glm::vec3(position)) ? 0 : 1;
		}
		CHECK(outside == 0);
	}
}

TEST_CASE("Animation: the skinned rig matches its golden image" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RigPicture picture(device);
	std::vector<JointPose> pose = picture.Sample("walk", 0.25);
	const std::vector<JointPose> wave = picture.Sample("wave", 0.5);
	for (const char* joint : { "UpperArm.R", "LowerArm.R", "Hand.R" })
	{
		pose[*picture.Rig->FindJoint(joint)] = wave[*picture.Rig->FindJoint(joint)];
	}
	picture.DrawSkinned(pose, pose, Place(glm::vec3(0.0f, 0.0f, -0.3f)));
	static_cast<void>(picture.Render());
	CheckGoldenTexture(device, picture.Fixture.Target, "SkinnedRigWalkWave");
}

TEST_CASE("Animation: skinned draws are culled by where the pose puts them" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RigPicture picture(device);
	picture.Scene.DrawItems.clear();
	std::vector<JointPose> moved = picture.Rig->GetRestPose();
	moved[0].Translation.x += 40.0f;
	// The camera looks at where the pose is, 40 m from where the mesh was bound.
	CameraComponent camera;
	camera.Near = 0.1f;
	camera.Far = 30.0f;
	picture.View = MakeView(glm::vec3(40.0f, 1.2f, 3.0f), glm::vec3(40.0f, 1.0f, 0.0f), camera, 1.0f);
	picture.Scene.DrawItems.emplace_back(); // the ground's place, which DrawSkinned keeps
	picture.Scene.DrawItems.back().Mesh = picture.BodyHandle;
	picture.DrawSkinned(moved, moved, glm::mat4(1.0f));
	picture.Scene.DrawItems.erase(picture.Scene.DrawItems.begin());
	const SceneRenderStats seen = picture.Fixture.Render(picture.Scene, picture.View);
	CHECK(seen.CulledDraws == 0);
	CHECK(seen.DrawCalls == 2);

	// And away from where it is bound it is culled, though its bind pose would be in view.
	picture.View = MakeView(glm::vec3(0.0f, 1.2f, 3.0f), glm::vec3(0.0f, 1.0f, 0.0f), camera, 1.0f);
	const SceneRenderStats unseen = picture.Fixture.Render(picture.Scene, picture.View);
	CHECK(unseen.DrawCalls == 0);
}

TEST_CASE("Animation: many skinned draws in one frame grow the joint buffer" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RigPicture picture(device);
	const std::vector<JointPose> pose = picture.Sample("walk", 0.25);
	const glm::mat4 transform = Place(glm::vec3(0.0f, 0.0f, -0.3f));
	picture.DrawSkinnedOnCpu(pose, transform);
	const Image cpu = picture.Render();

	// Forty animators of 21 joints: far more matrices than the buffer starts with. All but the last stand behind the
	// camera, so the picture shows the one whose matrices are at the end.
	picture.DrawSkinned(pose, pose, transform);
	const RenderPose seen = picture.Scene.Poses.front();
	const RenderDrawItem item = picture.Scene.DrawItems.back();
	picture.Scene.Poses.clear();
	picture.Scene.DrawItems.resize(1);
	for (int index = 0; index < 40; ++index)
	{
		RenderPose added = seen;
		if (index != 39)
		{
			added.Transform.Previous = added.Transform.Current = Place(glm::vec3(0.0f, 0.0f, 20.0f));
		}
		picture.Scene.Poses.push_back(std::move(added));
		picture.Scene.DrawItems.push_back(item);
		picture.Scene.DrawItems.back().Pose = index;
	}
	// Behind the camera they cast no shadow into the view either: the sun comes from the front.
	CHECK(CountDifferences(picture.Render(), cpu) <= 20);
	CHECK(CountDifferences(picture.Render(), cpu) <= 20);
}

TEST_CASE("Animation: every character of a frame has its own pose, and so has its shadow" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RigPicture picture(device);
	const std::array<std::vector<JointPose>, 2> poses = { picture.Sample("wave", 0.5), picture.Sample("walk", 0.25) };
	const std::array<glm::mat4, 2> places = { Place(glm::vec3(-0.6f, 0.0f, -0.5f)),
		                                      Place(glm::vec3(0.6f, 0.0f, -0.5f)) };
	const auto draw = [&](bool onCpu) {
		std::vector<RenderDrawItem> items;
		std::vector<RenderPose> drawn;
		for (size_t index = 0; index < poses.size(); ++index)
		{
			if (onCpu)
			{
				picture.DrawSkinnedOnCpu(poses[index], places[index]);
			}
			else
			{
				picture.DrawSkinned(poses[index], poses[index], places[index]);
				drawn.push_back(picture.Scene.Poses.front());
				picture.Scene.DrawItems.back().Pose = static_cast<int32_t>(index);
			}
			items.push_back(picture.Scene.DrawItems.back());
		}
		picture.Scene.DrawItems.resize(1);
		picture.Scene.DrawItems.insert(picture.Scene.DrawItems.end(), items.begin(), items.end());
		picture.Scene.Poses = std::move(drawn);
		return picture.Render();
	};
	CHECK(CountDifferences(draw(false), draw(true)) <= 20);
}

TEST_CASE("Animation: a model drawn whole shows its skin in the rest pose" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RigPicture picture(device);
	const AssetHandle handle = picture.Fixture.Project.Assets.GetHandle("Assets/Rig.glb");
	const Ref<Model> model = picture.Fixture.Project.Assets.GetAsset<Model>(handle);
	const glm::mat4 transform = Place(glm::vec3(0.0f, 0.0f, -0.3f), 1.0f, Turned(glm::vec3(0, 1, 0), 40.0f));

	picture.Scene.DrawItems.resize(1);
	picture.Scene.DrawItems.push_back(MakeDraw(handle, transform));
	const Image whole = picture.Render();

	// The reference: the body skinned on the CPU and the other meshes where their nodes are.
	picture.DrawSkinnedOnCpu(picture.Rig->GetRestPose(), transform);
	picture.Scene.DrawItems.back().MaterialOverrides.clear();
	for (const ModelNode& node : model->GetNodes())
	{
		if (node.Mesh.IsValid() && node.Skin < 0)
		{
			picture.Scene.DrawItems.push_back(MakeDraw(node.Mesh, transform * node.ModelTransform));
		}
	}
	CHECK(CountDifferences(whole, picture.Render()) <= 20);
}

TEST_CASE("Animation: extraction gives the poses of the last two ticks and snaps them")
{
	AnimationScene scene;
	REQUIRE(scene.Scene->GetScheduler().AddSystem(CreateScope<RenderExtractionSystem>()).HasValue());
	RenderExtractionSystem& extraction = *RenderExtractionSystem::Find(*scene.Scene);
	scene.Play("walk");
	scene.Step(1);
	scene.Step(1);
	const RenderScene& render = extraction.GetRenderScene();
	REQUIRE(render.Poses.size() == 1);
	CHECK(render.Poses[0].Animator == scene.Animator.GetUUID());
	CHECK(render.Poses[0].Skeleton == scene.Component().Skeleton);
	const uint32_t hips = scene.Joint("Hips");
	CHECK(render.Poses[0].Previous[hips].Translation.z == doctest::Approx(0.3f));
	CHECK(render.Poses[0].Current[hips].Translation.z == doctest::Approx(0.6f));
	const auto body = std::ranges::find_if(render.DrawItems, [](const RenderDrawItem& item) { return item.Pose == 0; });
	CHECK(body != render.DrawItems.end());

	extraction.Snap(scene.Animator.GetUUID());
	scene.Step(1);
	CHECK(render.Poses[0].Previous[hips] == render.Poses[0].Current[hips]);
	extraction.ResetHistory();
	scene.Step(1);
	CHECK(render.Poses[0].Previous == render.Poses[0].Current);

	// The joints of another skeleton do not move here from where those of the last one were, also when there are as
	// many.
	const Ref<Skeleton> rig = scene.Project.Assets.GetAsset<Skeleton>(scene.Component().Skeleton);
	std::vector<SkeletonJoint> joints = rig->GetJoints();
	joints[0].Rest.Translation.y += 5.0f;
	const AssetHandle other(0x7001);
	scene.Project.Assets.RegisterBuiltinAsset(
		other, AssetType::Skeleton, "Test/Other", [joints] { return Ref<Asset>(CreateRef<Skeleton>(joints)); });
	scene.Component().Skeleton = other;
	scene.Step(1);
	REQUIRE(render.Poses[0].Current.size() == rig->GetJointCount());
	CHECK(render.Poses[0].Previous == render.Poses[0].Current);
	scene.Step(1);
	CHECK(render.Poses[0].Previous.size() == rig->GetJointCount());
}
