#pragma once

#include "Gambit/Core/UUID.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Project/ProjectSettings.h"

#include <cstdint>
#include <numbers>
#include <vector>

// The components the renderer reads (D-020: plain data). Render extraction copies them into a RenderScene every tick
// (D-032); the renderer never reads the World. Directions follow glTF: cameras look and lights shine along the
// entity's local -Z axis, +Y is up.

namespace Gambit
{
	class TypeRegistry;

	// Draws a mesh with the entity's world transform.
	struct MeshRendererComponent
	{
		// A Mesh asset (or a Model asset: then every mesh of the model, placed by its nodes).
		UUID Mesh;
		// The submesh to draw; -1 draws all of them.
		int32_t SubmeshIndex = -1;
		// Replaces the mesh's material of slot i with MaterialOverrides[i] where that is not null.
		std::vector<UUID> MaterialOverrides;
		bool CastShadows = true;
		bool ReceiveShadows = true;
		bool Visible = true;
	};

	enum class ProjectionType : uint8_t
	{
		Perspective,
		Orthographic
	};

	// How far the morph targets of the entity's mesh are applied (D-140), by the order of the targets. Targets
	// without a weight here keep the mesh's default, so does a mesh without this component.
	struct MorphWeightsComponent
	{
		std::vector<float> Weights;
	};

	// Plays a vertex cache on the entity's mesh (D-141): the mesh takes the shape of the cache at Time. Simulation
	// state like an animation layer (D-118).
	struct VertexCacheComponent
	{
		UUID Cache;         // a VertexCache asset; null: the mesh keeps its shape
		double Time = 0.0;  // seconds within the cache
		float Speed = 1.0f; // negative: backwards
		bool Loop = true;   // from the last frame on to the first
		bool Playing = true;
	};

	// A camera looking along the entity's -Z axis. The aspect ratio comes from the view it renders.
	struct CameraComponent
	{
		ProjectionType Projection = ProjectionType::Perspective;
		float VerticalFOV = 60.0f; // degrees, perspective only
		float Near = 0.1f;
		float Far = 1000.0f;
		float OrthoSize = 10.0f; // the height of the view volume in world units, orthographic only
		// The camera the game renders through (the one with the smallest UUID when several are primary).
		bool Primary = true;
		// What is behind everything when no skybox is drawn: linear RGB, a display color that looks the same at every
		// exposure (D-068).
		glm::vec4 ClearColor{ 0.05f, 0.05f, 0.06f, 1.0f };
	};

	// Lumens of a point or spot light per candela of luminous intensity in every direction: 4 pi steradians (the light
	// components hold lumens, glTF and the shaders candela).
	inline constexpr float LumensPerCandela = 4.0f * std::numbers::pi_v<float>;

	// How the edge of a shadow is filtered.
	enum class ShadowFilter : uint8_t
	{
		PCF, // percentage-closer filtering: an edge of the same softness everywhere (ShadowSoftness)
		PCSS // percentage-closer soft shadows: the penumbra of the light's size, sharp where a caster touches
	};

	// Sunlight: parallel rays along the entity's -Z axis.
	struct DirectionalLightComponent
	{
		glm::vec3 Color{ 1.0f };       // linear RGB
		float Illuminance = 100000.0f; // lux on a surface facing the light (direct sun is about 100000)
		bool CastShadows = true;
		ShadowFilter Filter = ShadowFilter::PCF;
		float ShadowSoftness = 0.03f;       // PCF: the radius of the filter in world units
		float LightAngularDiameter = 0.53f; // PCSS: the diameter of the sun's disk in degrees
	};

	// Light from a point in all directions.
	struct PointLightComponent
	{
		glm::vec3 Color{ 1.0f };
		float Intensity = 800.0f; // luminous power in lumens (a 60 W incandescent bulb is about 800)
		float Range = 10.0f;      // the distance at which the light fades out completely; 0 means no limit
		bool CastShadows = true;
		ShadowFilter Filter = ShadowFilter::PCF;
		float ShadowSoftness = 0.02f; // PCF: the radius of the filter in world units
		float SourceRadius = 0.05f;   // PCSS: the radius of the light's source in world units
	};

	// A cone of light along the entity's -Z axis.
	struct SpotLightComponent
	{
		glm::vec3 Color{ 1.0f };
		float Intensity = 800.0f;     // lumens, as a point light of the same power (the cone masks it)
		float Range = 10.0f;          // 0 means no limit
		float InnerConeAngle = 20.0f; // degrees from the axis where the light starts to fade
		float OuterConeAngle = 30.0f; // degrees from the axis where it has faded out
		bool CastShadows = true;
		ShadowFilter Filter = ShadowFilter::PCF;
		float ShadowSoftness = 0.02f; // PCF: the radius of the filter in world units
		float SourceRadius = 0.05f;   // PCSS: the radius of the light's source in world units
	};

	// cd/m^2 of an environment value of 1, the default: a sky that gives a surface some 15000 lux, under the default
	// exposure of daylight.
	inline constexpr float DefaultEnvironmentIntensity = 10000.0f;

	// The sky around the scene and the image-based light it sheds (D-048). One applies per scene: the active entity
	// with the smallest UUID that has one.
	struct EnvironmentComponent
	{
		// An Environment asset (.hdr); null uses the project's default environment, or the built-in sky.
		UUID Environment;
		float Intensity = DefaultEnvironmentIntensity; // cd/m^2 of a value of 1 in the environment
		float Rotation = 0.0f;                         // degrees about +Y (yaw)
		bool SkyboxVisible = true;                     // drawn behind the scene (the camera's ClearColor otherwise)
		float SkyboxBlur = 0.0f;                       // 0 sharp, 1 as blurred as the roughest reflection
	};

	// What a view shows instead of its picture, to look at what the renderer computes.
	enum class RenderDebugView : uint8_t
	{
		None,
		Cascades,         // the sun's cascades in colors, darker where the sun does not reach
		ShadowMap,        // the depth of the cascade maps, four to a picture (bright is near the sun)
		Normals,          // the view-space normals of the depth prepass, as n / 2 + 1 / 2
		AmbientOcclusion, // the screen-space occlusion (white: open)
		Edges             // the edges that anti-aliasing finds: red left of a pixel, green above it
	};

	// The shadows, ambient occlusion and anti-aliasing of a scene. One applies per scene: the active entity with the
	// smallest UUID that has one; without one, the project's Rendering defaults (D-058).
	struct RenderSettingsComponent
	{
		ShadowSettings Shadows;
		AmbientOcclusionSettings AmbientOcclusion;
		AntiAliasingMode AntiAliasing = AntiAliasingMode::SMAA;
		RenderDebugView DebugView = RenderDebugView::None;
	};

	// How a camera finds its exposure.
	enum class ExposureMode : uint8_t
	{
		Project, // the project's Rendering.ExposureEV100 (or what the view asks for)
		Manual,  // the component's ExposureEV100
		Auto     // measured from the picture and adapted over time (presentation only)
	};

	// The post-processing of a camera (D-049). On a camera's entity it applies to that camera; on an entity without a
	// camera it applies to every camera that has none of its own (the one with the smallest UUID when there are more).
	struct PostProcessComponent
	{
		ExposureMode Exposure = ExposureMode::Project;
		float ExposureEV100 = 15.0f;       // Manual
		float ExposureCompensation = 0.0f; // stops brighter, in every mode
		float AutoMinEV100 = -4.0f;        // the range Auto stays in
		float AutoMaxEV100 = 20.0f;
		float AdaptationSpeed = 3.0f; // per second: the difference to the measured exposure shrinks by e^-speed
		float BloomIntensity = 0.04f; // the share of the picture that is scattered; 0 turns bloom off
		bool OverrideTonemapper = false;
		Tonemapper Tonemap = Tonemapper::ACES; // with OverrideTonemapper; else the project's
		float Contrast = 1.0f;                 // around middle grey
		float Saturation = 1.0f;
		float Temperature = 0.0f; // -1 cooler .. 1 warmer
		float Tint = 0.0f;        // -1 greener .. 1 more magenta
	};

	// Registers the enum "ProjectionType" and the components "MeshRenderer", "MorphWeights", "VertexCache", "Camera",
	// "DirectionalLight", "PointLight", "SpotLight", "Environment", "RenderSettings" and "PostProcess" and the enums
	// "ShadowFilter", "RenderDebugView" and "ExposureMode" (after RegisterProjectTypes, whose types they use).
	void RegisterRenderComponents(TypeRegistry& registry);
}
