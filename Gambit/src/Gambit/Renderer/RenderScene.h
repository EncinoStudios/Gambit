#pragma once

#include "Gambit/Animation/Pose.h"
#include "Gambit/Asset/AssetType.h"
#include "Gambit/Core/UUID.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Project/ProjectSettings.h"
#include "Gambit/Renderer/Components/RenderComponents.h"
#include "Gambit/Renderer/DebugDraw.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace Gambit
{
	// The transform of an extracted object at the previous and at the current tick: the renderer draws it at
	// Interpolate(alpha), so the render rate is independent of the simulation rate (D-011, D-032).
	struct RenderTransform
	{
		glm::mat4 Previous{ 1.0f };
		glm::mat4 Current{ 1.0f };

		// Translation and scale interpolate linearly, rotation along the shorter arc; alpha 0 is the previous tick,
		// 1 the current one. Matrices that are not translation-rotation-scale (shear from non-uniform parent scale)
		// snap to Current.
		[[nodiscard]] glm::mat4 Interpolate(float alpha) const;
	};

	struct RenderCamera
	{
		UUID Entity;
		RenderTransform Transform; // camera to world
		CameraComponent Camera;
		float ExposureEV100 = 15.0f; // what this camera is exposed with (D-046)
		// The camera's own post-processing, else the scene's global one.
		std::optional<PostProcessComponent> Post{};
		// Changes when the camera was teleported (RenderExtractionSystem::Snap): what renderers accumulated for its
		// view (auto-exposure) belongs to another place then.
		uint64_t HistoryEpoch = 0;
	};

	// The vertex cache an entity plays (D-141), with its time of the previous and of the current tick.
	struct RenderVertexCache
	{
		AssetHandle Cache;
		double PreviousTime = 0.0;
		double Time = 0.0;
		bool Loop = true;
	};

	struct RenderDrawItem
	{
		UUID Entity; // of one item only: a morphed mesh has its vertex streams by it
		RenderTransform Transform;
		AssetHandle Mesh; // a Mesh or a Model
		int32_t SubmeshIndex = -1;
		std::vector<AssetHandle> MaterialOverrides;
		bool CastShadows = true;
		bool ReceiveShadows = true;
		int32_t Pose = -1; // into RenderScene::Poses: a SkinnedMesh posed by that animator
		// The entity's MorphWeights of the previous and of the current tick (D-140), empty without the component; the
		// renderer fills in the mesh's default weights.
		std::vector<float> MorphPrevious;
		std::vector<float> MorphCurrent;
		std::optional<RenderVertexCache> Cache;
	};

	// The pose of an animator that skinned meshes are drawn with (D-116): its joint locals of the previous and of the
	// current tick, empty while it has no pose (the rest pose is drawn). The vertices are in the space of the
	// animator's entity.
	struct RenderPose
	{
		UUID Animator;
		AssetHandle Skeleton;
		RenderTransform Transform; // the animator's entity to world
		std::vector<JointPose> Previous;
		std::vector<JointPose> Current;
	};

	struct RenderDirectionalLight
	{
		UUID Entity;
		RenderTransform Transform;
		DirectionalLightComponent Light;
	};

	struct RenderPointLight
	{
		UUID Entity;
		RenderTransform Transform;
		PointLightComponent Light;
	};

	struct RenderSpotLight
	{
		UUID Entity;
		RenderTransform Transform;
		SpotLightComponent Light;
	};

	// The environment of a scene (D-048): the sky around it and the image-based light it sheds.
	struct RenderEnvironment
	{
		AssetHandle Map; // an Environment asset; null: no sky and no light from all around
		float Intensity = DefaultEnvironmentIntensity;
		float Rotation = 0.0f; // degrees about +Y
		bool SkyboxVisible = true;
		float SkyboxBlur = 0.0f; // 0..1
	};

	// What the renderer needs to know about a world, copied from its components by the RenderExtractionSystem (D-032).
	// The renderer reads only this, never the World. Lists are in the order of the entities' UUIDs.
	struct RenderScene
	{
		std::vector<RenderCamera> Cameras;
		std::vector<RenderDrawItem> DrawItems;
		std::vector<RenderPose> Poses; // of the animators that draw items name
		std::vector<RenderDirectionalLight> DirectionalLights;
		std::vector<RenderPointLight> PointLights;
		std::vector<RenderSpotLight> SpotLights;
		RenderEnvironment Environment;
		// The scene's RenderSettings component, else the project's defaults (D-058).
		ShadowSettings Shadows;
		AmbientOcclusionSettings AmbientOcclusion;
		AntiAliasingMode AntiAliasing = AntiAliasingMode::SMAA;
		RenderDebugView DebugView = RenderDebugView::None;
		// The post-processing of cameras without their own, for views that are not made from a scene camera.
		std::optional<PostProcessComponent> Post{};
		std::vector<DebugLine> DebugLines;
		uint64_t Tick = 0;         // the world's tick when it was extracted
		double Time = 0.0;         // the world's simulated seconds when it was extracted
		double PreviousTime = 0.0; // and at the extraction before (Time again for the first one)
		// Changes when the history the scene came from was reset (a scene load): renderers then forget what they
		// accumulated over earlier frames (auto-exposure). Unique across extraction systems.
		uint64_t HistoryEpoch = 0;
		// The project's rendering defaults, for views that are not made from a scene camera (the editor's).
		RenderingSettings Rendering;

		// The primary camera with the smallest UUID; null when there is none.
		[[nodiscard]] const RenderCamera* FindPrimaryCamera() const;
		// The simulated seconds at the interpolation factor `alpha` (0 = the previous tick, 1 = the current one), what
		// shaders animate with (FrameConstants::Time).
		[[nodiscard]] double GetTime(float alpha) const;
		void Clear();
	};
}
