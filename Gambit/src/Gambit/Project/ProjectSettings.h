#pragma once

#include "Gambit/Audio/AudioSettings.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Core/UUID.h"
#include "Gambit/Physics/PhysicsSettings.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace Gambit
{
	class TypeRegistry;

	// How edges are smoothed (D-121, D-134).
	enum class AntiAliasingMode : uint8_t
	{
		None,
		SMAA // SMAA 1x on the tonemapped picture, the reference's High preset
	};

	// The tone mapping operator of the final image (D-032).
	enum class Tonemapper : uint8_t
	{
		ACES,
		KhronosPBRNeutral,
		AgX,
		Reinhard,
		None // clamps: for looking at the values themselves
	};

	// The range of exposure values (EV100) that settings and components accept.
	inline constexpr float MinExposureEV100 = -16.0f;
	inline constexpr float MaxExposureEV100 = 32.0f;

	// The folders of a project, relative to its root (D-014). Scenes, Data and Scripts hold assets next to Assets;
	// Comments holds the comment threads (D-052).
	struct ProjectDirectories
	{
		std::string Assets = "Assets";
		std::string Scripts = "Scripts";
		std::string Data = "Data";
		std::string Scenes = "Scenes";
		std::string Comments = "Comments";
	};

	// The depth precision of the directional light's shadow maps.
	enum class ShadowDepthFormat : uint8_t
	{
		D16, // half the memory and bandwidth
		D32
	};

	// Shadows of the sun (cascaded shadow maps) and of point and spot lights. Biases are in shadow map texels, so they
	// follow each map's resolution and coverage. The renderer keeps every value within its range.
	struct ShadowSettings
	{
		bool Enabled = true;
		uint32_t CascadeCount = 4;  // 1..4
		float SplitLambda = 0.75f;  // where the cascades end: 0 evenly spaced, 1 logarithmic
		float Distance = 100.0f;    // how far from the camera the sun casts shadows, in world units
		float DistanceFade = 0.1f;  // the last part of the distance over which they fade out (0..1)
		float CascadeBlend = 0.1f;  // the last part of a cascade blended into the next (0..0.5)
		uint32_t Resolution = 2048; // texels per side of a cascade, 1024..4096
		ShadowDepthFormat DepthFormat = ShadowDepthFormat::D32;
		float ConstantBias = 0.5f;      // towards the light
		float SlopeBias = 1.0f;         // towards the light, times the slope of the surface seen from the light
		float NormalBias = 1.0f;        // along the surface's normal, times the sine of the angle to the light
		uint32_t FilterSamples = 24;    // shadow map lookups per pixel and light, 1..64
		uint32_t BlockerSamples = 16;   // lookups of the PCSS blocker search, 1..64
		uint32_t LocalResolution = 512; // texels per side of a point or spot light's maps, 256..1024
		uint32_t MaxLocalLights = 4;    // point and spot lights that cast shadows at once, 0..8
	};

	// Screen-space ambient occlusion (ground truth ambient occlusion) of the light from all around.
	struct AmbientOcclusionSettings
	{
		bool Enabled = true;
		bool HalfResolution = false;
		float Radius = 0.5f;         // how far occluders are looked for, in world units
		float Intensity = 1.0f;      // the exponent of the visibility: 0 none, above 1 darker
		float Falloff = 0.5f;        // the outer part of the radius over which occluders fade out (0..1)
		uint32_t Slices = 3;         // directions per pixel, 1..8
		uint32_t Steps = 6;          // samples per side of a direction, 1..16
		uint32_t BlurRadius = 4;     // texels of the edge-preserving blur, 0..8
		float BlurTolerance = 0.02f; // depth difference the blur crosses, relative to the depth
	};

	// Rendering defaults of the project; scenes may override them.
	struct RenderingSettings
	{
		UUID Environment; // the HDRI (an Environment asset); null for none (D-048)
		Tonemapper Tonemap = Tonemapper::ACES;
		// The exposure (EV100) of every camera that does not set its own (D-046).
		float ExposureEV100 = 15.0f;
		// The shadows and ambient occlusion of scenes without a RenderSettings component (D-058).
		ShadowSettings Shadows;
		AmbientOcclusionSettings AmbientOcclusion;
		// The anti-aliasing of scenes without a RenderSettings component (D-134).
		AntiAliasingMode AntiAliasing = AntiAliasingMode::SMAA;
	};

	// What `gambit export` needs to know (D-070).
	struct ExportSettings
	{
		std::string OutputName; // the name of the exported game; the project name when empty
		bool Compress = true;   // compress the blocks of the content pack
	};

	// The contents of a .gproject file (D-025): plain data, reflected as the struct "ProjectSettings" (see
	// RegisterProjectTypes), so the file, the inspector, the CLI and scripts all read it the same way.
	struct ProjectSettings
	{
		std::string Name;
		std::string StartScene; // project-relative .gscene path; empty when the project has no scene yet
		ProjectDirectories Directories;
		uint32_t SimulationHz = 60; // fixed simulation ticks per second (D-011)
		uint64_t DefaultSeed = 1;   // the seed of new scenes
		std::string InputActionsPath =
			"InputActions.json"; // project-relative path of the input mapping (D-012); "InputActions" in files
		RenderingSettings Rendering;
		ExportSettings Export;
		PhysicsSettings Physics;
		AudioSettings Audio;
	};

	// Whether `name` can be a project name, which also names the .gproject file: 1 to 64 characters of valid UTF-8,
	// without control characters or any of < > : " / \ | ? *, not ending in a dot or a space and not a reserved
	// Windows device name.
	[[nodiscard]] bool IsValidProjectName(std::string_view name) noexcept;

	// Checks everything the types cannot: names, hz and exposure ranges, and that every path is a normalized
	// relative path inside the project, the five directories being distinct.
	[[nodiscard]] Result<void> ValidateProjectSettings(const ProjectSettings& settings);

	// Registers the enums "Tonemapper" and "ShadowDepthFormat" and the structs "ShadowSettings",
	// "AmbientOcclusionSettings", "ProjectDirectories", "RenderingSettings", "ExportSettings" and
	// "ProjectSettings" (RegisterPhysicsSettingsTypes and
	// RegisterAudioSettingsTypes come first).
	void RegisterProjectTypes(TypeRegistry& registry);
}
