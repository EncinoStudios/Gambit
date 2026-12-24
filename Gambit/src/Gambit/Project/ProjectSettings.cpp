#include "gbpch.h"

#include "Gambit/Project/ProjectSettings.h"

#include "Gambit/Core/FileSystem.h"
#include "Gambit/Core/FixedTimestepClock.h"
#include "Gambit/Core/Utf8.h"
#include "Gambit/Reflection/TypeRegistry.h"

#include <set>

namespace Gambit
{
	namespace
	{
		constexpr size_t MaxProjectNameLength = 64;
		constexpr std::string_view ForbiddenNameCharacters = "<>:\"/\\|?*";

		// A normalized path below the project root (no "..", no leading slash, no drive).
		Result<void> CheckProjectPath(std::string_view what, std::string_view path, bool allowEmpty)
		{
			if (path.empty())
			{
				if (allowEmpty)
				{
					return {};
				}
				return Error::Format("{} must not be empty", what);
			}
			Result<std::string> normalized = FileSystem::NormalizePath(path);
			if (!normalized || normalized->empty() || FileSystem::IsAbsolutePath(*normalized) || *normalized != path)
			{
				return Error::Format(
					"{} '{}' must be a normalized path relative to the project (forward slashes, no '..')", what, path);
			}
			return {};
		}
	}

	bool IsValidProjectName(std::string_view name) noexcept
	{
		if (name.empty() || name.size() > MaxProjectNameLength || !IsValidUtf8(name))
		{
			return false;
		}
		if (name.back() == '.' || name.back() == ' ')
		{
			return false;
		}
		const bool badCharacter = std::ranges::any_of(name, [](char character) {
			return static_cast<unsigned char>(character) < 0x20 || character == 0x7F
				|| ForbiddenNameCharacters.find(character) != std::string_view::npos;
		});
		return !badCharacter && !FileSystem::IsReservedDeviceName(name) && name != "." && name != "..";
	}

	Result<void> ValidateProjectSettings(const ProjectSettings& settings)
	{
		if (!IsValidProjectName(settings.Name))
		{
			return Error::Format(
				"'{}' is not a valid project name: use 1 to {} characters without control characters or any of "
				"{}, not ending in a dot or space",
				settings.Name, MaxProjectNameLength, ForbiddenNameCharacters);
		}
		if (settings.SimulationHz < 1 || settings.SimulationHz > FixedTimestepClock::MaxSimulationHz)
		{
			return Error::Format(
				"SimulationHz must be between 1 and {}, not {}", FixedTimestepClock::MaxSimulationHz,
				settings.SimulationHz);
		}
		const float ev100 = settings.Rendering.ExposureEV100;
		if (!std::isfinite(ev100) || ev100 < MinExposureEV100 || ev100 > MaxExposureEV100)
		{
			return Error::Format(
				"Rendering.ExposureEV100 must be between {} and {}", MinExposureEV100, MaxExposureEV100);
		}
		if (!settings.Export.OutputName.empty() && !IsValidProjectName(settings.Export.OutputName))
		{
			return Error::Format("Export.OutputName '{}' is not a valid file name", settings.Export.OutputName);
		}

		if (Result<void> valid = ValidatePhysicsSettings(settings.Physics); !valid)
		{
			return valid;
		}

		if (Result<void> valid = ValidateAudioSettings(settings.Audio); !valid)
		{
			return valid;
		}

		const ProjectDirectories& directories = settings.Directories;
		const std::pair<std::string_view, const std::string&> named[] = {
			{ "Directories.Assets", directories.Assets },     { "Directories.Scripts", directories.Scripts },
			{ "Directories.Data", directories.Data },         { "Directories.Scenes", directories.Scenes },
			{ "Directories.Comments", directories.Comments },
		};
		std::set<std::string_view> seen;
		for (const auto& [what, path] : named)
		{
			if (Result<void> valid = CheckProjectPath(what, path, false); !valid)
			{
				return valid;
			}
			if (!seen.insert(path).second)
			{
				return Error::Format("{} '{}' is used by another directory", what, path);
			}
		}
		if (Result<void> valid = CheckProjectPath("StartScene", settings.StartScene, true); !valid)
		{
			return valid;
		}
		return CheckProjectPath("InputActions", settings.InputActionsPath, false);
	}

	void RegisterProjectTypes(TypeRegistry& registry)
	{
		registry.RegisterEnum<AntiAliasingMode>("AntiAliasingMode")
			.Value("None", AntiAliasingMode::None)
			.Value("SMAA", AntiAliasingMode::SMAA);

		registry.RegisterEnum<Tonemapper>("Tonemapper")
			.Value("ACES", Tonemapper::ACES)
			.Value("KhronosPBRNeutral", Tonemapper::KhronosPBRNeutral)
			.Value("AgX", Tonemapper::AgX)
			.Value("Reinhard", Tonemapper::Reinhard)
			.Value("None", Tonemapper::None);

		registry.RegisterStruct<ProjectDirectories>("ProjectDirectories")
			.Field("Assets", &ProjectDirectories::Assets, Attr::Tooltip{ "Imported assets with their .meta files" })
			.Field("Scripts", &ProjectDirectories::Scripts, Attr::Tooltip{ "Lua scripts" })
			.Field("Data", &ProjectDirectories::Data, Attr::Tooltip{ "Data tables (CSV)" })
			.Field("Scenes", &ProjectDirectories::Scenes, Attr::Tooltip{ "Scenes and prefabs" })
			.Field("Comments", &ProjectDirectories::Comments, Attr::Tooltip{ "Comment threads" });

		registry.RegisterEnum<ShadowDepthFormat>("ShadowDepthFormat")
			.Value("D16", ShadowDepthFormat::D16)
			.Value("D32", ShadowDepthFormat::D32);

		registry.RegisterStruct<ShadowSettings>("ShadowSettings")
			.Field("Enabled", &ShadowSettings::Enabled)
			.Field("CascadeCount", &ShadowSettings::CascadeCount, Attr::Range{ 1.0, 4.0 })
			.Field(
				"SplitLambda", &ShadowSettings::SplitLambda, Attr::Range{ 0.0, 1.0 },
				Attr::Tooltip{ "0 evenly spaced cascades, 1 logarithmic" })
			.Field(
				"Distance", &ShadowSettings::Distance, Attr::Range{ 1.0, 10000.0 },
				Attr::Tooltip{ "How far from the camera the sun casts shadows" })
			.Field("DistanceFade", &ShadowSettings::DistanceFade, Attr::Range{ 0.0, 1.0 })
			.Field("CascadeBlend", &ShadowSettings::CascadeBlend, Attr::Range{ 0.0, 0.5 })
			.Field("Resolution", &ShadowSettings::Resolution, Attr::Range{ 1024.0, 4096.0 })
			.Field("DepthFormat", &ShadowSettings::DepthFormat)
			.Field("ConstantBias", &ShadowSettings::ConstantBias, Attr::Range{ 0.0, 16.0 }, Attr::Tooltip{ "Texels" })
			.Field("SlopeBias", &ShadowSettings::SlopeBias, Attr::Range{ 0.0, 16.0 }, Attr::Tooltip{ "Texels" })
			.Field("NormalBias", &ShadowSettings::NormalBias, Attr::Range{ 0.0, 16.0 }, Attr::Tooltip{ "Texels" })
			.Field("FilterSamples", &ShadowSettings::FilterSamples, Attr::Range{ 1.0, 64.0 })
			.Field("BlockerSamples", &ShadowSettings::BlockerSamples, Attr::Range{ 1.0, 64.0 })
			.Field("LocalResolution", &ShadowSettings::LocalResolution, Attr::Range{ 256.0, 1024.0 })
			.Field(
				"MaxLocalLights", &ShadowSettings::MaxLocalLights, Attr::Range{ 0.0, 8.0 },
				Attr::Tooltip{ "Point and spot lights that cast shadows at once" });

		registry.RegisterStruct<AmbientOcclusionSettings>("AmbientOcclusionSettings")
			.Field("Enabled", &AmbientOcclusionSettings::Enabled)
			.Field("HalfResolution", &AmbientOcclusionSettings::HalfResolution)
			.Field("Radius", &AmbientOcclusionSettings::Radius, Attr::Range{ 0.01, 10.0 })
			.Field("Intensity", &AmbientOcclusionSettings::Intensity, Attr::Range{ 0.0, 4.0 })
			.Field("Falloff", &AmbientOcclusionSettings::Falloff, Attr::Range{ 0.0, 1.0 })
			.Field("Slices", &AmbientOcclusionSettings::Slices, Attr::Range{ 1.0, 8.0 })
			.Field("Steps", &AmbientOcclusionSettings::Steps, Attr::Range{ 1.0, 16.0 })
			.Field("BlurRadius", &AmbientOcclusionSettings::BlurRadius, Attr::Range{ 0.0, 8.0 })
			.Field("BlurTolerance", &AmbientOcclusionSettings::BlurTolerance, Attr::Range{ 0.001, 1.0 });

		registry.RegisterStruct<RenderingSettings>("RenderingSettings")
			.Field("Environment", &RenderingSettings::Environment, Attr::AssetType{ "Environment" })
			.Field("Tonemapper", &RenderingSettings::Tonemap)
			.Field(
				"ExposureEV100", &RenderingSettings::ExposureEV100, Attr::Range{ MinExposureEV100, MaxExposureEV100 },
				Attr::Tooltip{ "Exposure value at ISO 100: about 15 in sunlight, 7 indoors" })
			.Field("Shadows", &RenderingSettings::Shadows)
			.Field("AmbientOcclusion", &RenderingSettings::AmbientOcclusion)
			.Field("AntiAliasing", &RenderingSettings::AntiAliasing);

		registry.RegisterStruct<ExportSettings>("ExportSettings")
			.Field("OutputName", &ExportSettings::OutputName, Attr::Tooltip{ "Name of the exported game" })
			.Field("Compress", &ExportSettings::Compress);

		registry.RegisterStruct<ProjectSettings>("ProjectSettings")
			.Field("Name", &ProjectSettings::Name)
			.Field("StartScene", &ProjectSettings::StartScene, Attr::Tooltip{ "The scene the game starts with" })
			.Field("Directories", &ProjectSettings::Directories)
			.Field("SimulationHz", &ProjectSettings::SimulationHz, Attr::Range{ 1.0, 1000.0 })
			.Field("DefaultSeed", &ProjectSettings::DefaultSeed)
			.Field("InputActions", &ProjectSettings::InputActionsPath)
			.Field("Rendering", &ProjectSettings::Rendering)
			.Field("Export", &ProjectSettings::Export)
			.Field("Physics", &ProjectSettings::Physics)
			.Field("Audio", &ProjectSettings::Audio);
	}
}
