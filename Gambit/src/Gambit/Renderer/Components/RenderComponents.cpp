#include "gbpch.h"

#include "Gambit/Renderer/Components/RenderComponents.h"

#include "Gambit/Reflection/TypeRegistry.h"

namespace Gambit
{
	void RegisterRenderComponents(TypeRegistry& registry)
	{
		registry.RegisterEnum<ProjectionType>("ProjectionType")
			.Value("Perspective", ProjectionType::Perspective)
			.Value("Orthographic", ProjectionType::Orthographic);

		registry.RegisterComponent<MeshRendererComponent>("MeshRenderer")
			.Field(
				"Mesh", &MeshRendererComponent::Mesh, Attr::AssetType{ "Mesh", "Model" },
				Attr::Tooltip{ "A mesh, or a model whose meshes are all drawn" })
			.Field(
				"SubmeshIndex", &MeshRendererComponent::SubmeshIndex, Attr::Range{ -1.0, 1024.0 },
				Attr::Tooltip{ "The submesh to draw; -1 draws all" })
			.Field(
				"MaterialOverrides", &MeshRendererComponent::MaterialOverrides, Attr::AssetType{ "Material" },
				Attr::Tooltip{ "Per material slot; null keeps the mesh's material" })
			.Field("CastShadows", &MeshRendererComponent::CastShadows)
			.Field("ReceiveShadows", &MeshRendererComponent::ReceiveShadows)
			.Field("Visible", &MeshRendererComponent::Visible);

		registry.RegisterComponent<MorphWeightsComponent>("MorphWeights")
			.Field(
				"Weights", &MorphWeightsComponent::Weights,
				Attr::Tooltip{ "One per morph target of the mesh, 1 applies it fully; more and less than that works" });

		registry.RegisterComponent<VertexCacheComponent>("VertexCache")
			.Field("Cache", &VertexCacheComponent::Cache, Attr::AssetType{ "VertexCache" })
			.Field("Time", &VertexCacheComponent::Time, Attr::Tooltip{ "Seconds within the cache" })
			.Field("Speed", &VertexCacheComponent::Speed)
			.Field("Loop", &VertexCacheComponent::Loop, Attr::Tooltip{ "From the last frame on to the first" })
			.Field("Playing", &VertexCacheComponent::Playing);

		registry.RegisterComponent<CameraComponent>("Camera")
			.Field("Projection", &CameraComponent::Projection)
			.Field(
				"VerticalFOV", &CameraComponent::VerticalFOV, Attr::Range{ 1.0, 179.0 },
				Attr::Tooltip{ "Degrees (perspective)" })
			.Field("Near", &CameraComponent::Near, Attr::Range{ 0.001, 1000.0 })
			.Field("Far", &CameraComponent::Far, Attr::Range{ 0.01, 1000000.0 })
			.Field(
				"OrthoSize", &CameraComponent::OrthoSize, Attr::Range{ 0.01, 10000.0 },
				Attr::Tooltip{ "Height of the view in world units (orthographic)" })
			.Field("Primary", &CameraComponent::Primary, Attr::Tooltip{ "The camera the game renders through" })
			.Field("ClearColor", &CameraComponent::ClearColor, Attr::Color{});

		registry.RegisterEnum<ShadowFilter>("ShadowFilter")
			.Value("PCF", ShadowFilter::PCF)
			.Value("PCSS", ShadowFilter::PCSS);

		const Attr::Range softnessRange{ 0.0, 10.0 };
		registry.RegisterComponent<DirectionalLightComponent>("DirectionalLight")
			.Field("Color", &DirectionalLightComponent::Color, Attr::Color{})
			.Field(
				"Illuminance", &DirectionalLightComponent::Illuminance, Attr::Range{ 0.0, 200000.0 },
				Attr::Tooltip{ "Lux; direct sunlight is about 100000" })
			.Field("CastShadows", &DirectionalLightComponent::CastShadows)
			.Field("ShadowFilter", &DirectionalLightComponent::Filter)
			.Field(
				"ShadowSoftness", &DirectionalLightComponent::ShadowSoftness, softnessRange,
				Attr::Tooltip{ "PCF: the filter radius in world units" })
			.Field(
				"LightAngularDiameter", &DirectionalLightComponent::LightAngularDiameter, Attr::Range{ 0.0, 30.0 },
				Attr::Tooltip{ "PCSS: degrees; the sun is about 0.53" });

		registry.RegisterComponent<PointLightComponent>("PointLight")
			.Field("Color", &PointLightComponent::Color, Attr::Color{})
			.Field(
				"Intensity", &PointLightComponent::Intensity, Attr::Range{ 0.0, 1000000.0 },
				Attr::Tooltip{ "Lumens; a 60 W bulb is about 800" })
			.Field(
				"Range", &PointLightComponent::Range, Attr::Range{ 0.0, 10000.0 },
				Attr::Tooltip{ "Where the light fades out; 0 means no limit" })
			.Field("CastShadows", &PointLightComponent::CastShadows)
			.Field("ShadowFilter", &PointLightComponent::Filter)
			.Field(
				"ShadowSoftness", &PointLightComponent::ShadowSoftness, softnessRange,
				Attr::Tooltip{ "PCF: the filter radius in world units" })
			.Field(
				"SourceRadius", &PointLightComponent::SourceRadius, softnessRange,
				Attr::Tooltip{ "PCSS: the size of the light's source in world units" });

		registry.RegisterComponent<SpotLightComponent>("SpotLight")
			.Field("Color", &SpotLightComponent::Color, Attr::Color{})
			.Field(
				"Intensity", &SpotLightComponent::Intensity, Attr::Range{ 0.0, 1000000.0 },
				Attr::Tooltip{ "Lumens, as a point light of the same power" })
			.Field(
				"Range", &SpotLightComponent::Range, Attr::Range{ 0.0, 10000.0 },
				Attr::Tooltip{ "Where the light fades out; 0 means no limit" })
			.Field(
				"InnerConeAngle", &SpotLightComponent::InnerConeAngle, Attr::Range{ 0.0, 89.0 },
				Attr::Tooltip{ "Degrees from the axis where the light starts to fade" })
			.Field(
				"OuterConeAngle", &SpotLightComponent::OuterConeAngle, Attr::Range{ 0.0, 89.0 },
				Attr::Tooltip{ "Degrees from the axis where the light has faded out" })
			.Field("CastShadows", &SpotLightComponent::CastShadows)
			.Field("ShadowFilter", &SpotLightComponent::Filter)
			.Field(
				"ShadowSoftness", &SpotLightComponent::ShadowSoftness, softnessRange,
				Attr::Tooltip{ "PCF: the filter radius in world units" })
			.Field(
				"SourceRadius", &SpotLightComponent::SourceRadius, softnessRange,
				Attr::Tooltip{ "PCSS: the size of the light's source in world units" });

		registry.RegisterComponent<EnvironmentComponent>("Environment")
			.Field(
				"Environment", &EnvironmentComponent::Environment, Attr::AssetType{ "Environment" },
				Attr::Tooltip{ "An .hdr environment; null for the project's default or the built-in sky" })
			.Field(
				"Intensity", &EnvironmentComponent::Intensity, Attr::Range{ 0.0, 1000000.0 },
				Attr::Tooltip{ "cd/m^2 of a value of 1 in the environment" })
			.Field(
				"Rotation", &EnvironmentComponent::Rotation, Attr::Range{ -360.0, 360.0 },
				Attr::Tooltip{ "Degrees about +Y" })
			.Field("SkyboxVisible", &EnvironmentComponent::SkyboxVisible)
			.Field(
				"SkyboxBlur", &EnvironmentComponent::SkyboxBlur, Attr::Range{ 0.0, 1.0 },
				Attr::Tooltip{ "0 sharp, 1 fully blurred" });

		registry.RegisterEnum<RenderDebugView>("RenderDebugView")
			.Value("None", RenderDebugView::None)
			.Value("Cascades", RenderDebugView::Cascades)
			.Value("ShadowMap", RenderDebugView::ShadowMap)
			.Value("Normals", RenderDebugView::Normals)
			.Value("AmbientOcclusion", RenderDebugView::AmbientOcclusion)
			.Value("Edges", RenderDebugView::Edges);

		registry.RegisterComponent<RenderSettingsComponent>("RenderSettings")
			.Field("Shadows", &RenderSettingsComponent::Shadows)
			.Field("AmbientOcclusion", &RenderSettingsComponent::AmbientOcclusion)
			.Field("AntiAliasing", &RenderSettingsComponent::AntiAliasing)
			.Field("DebugView", &RenderSettingsComponent::DebugView);

		registry.RegisterEnum<ExposureMode>("ExposureMode")
			.Value("Project", ExposureMode::Project)
			.Value("Manual", ExposureMode::Manual)
			.Value("Auto", ExposureMode::Auto);

		const Attr::Range exposureRange{ MinExposureEV100, MaxExposureEV100 };
		registry.RegisterComponent<PostProcessComponent>("PostProcess")
			.Field("ExposureMode", &PostProcessComponent::Exposure)
			.Field(
				"ExposureEV100", &PostProcessComponent::ExposureEV100, exposureRange,
				Attr::Tooltip{ "Manual exposure; 15 is bright daylight" })
			.Field(
				"ExposureCompensation", &PostProcessComponent::ExposureCompensation, Attr::Range{ -16.0, 16.0 },
				Attr::Tooltip{ "Stops brighter" })
			.Field("AutoMinEV100", &PostProcessComponent::AutoMinEV100, exposureRange)
			.Field("AutoMaxEV100", &PostProcessComponent::AutoMaxEV100, exposureRange)
			.Field(
				"AdaptationSpeed", &PostProcessComponent::AdaptationSpeed, Attr::Range{ 0.0, 100.0 },
				Attr::Tooltip{ "How fast auto exposure follows, per second" })
			.Field(
				"BloomIntensity", &PostProcessComponent::BloomIntensity, Attr::Range{ 0.0, 1.0 },
				Attr::Tooltip{ "The share of the light that glows; 0 turns bloom off" })
			.Field("OverrideTonemapper", &PostProcessComponent::OverrideTonemapper)
			.Field("Tonemapper", &PostProcessComponent::Tonemap)
			.Field("Contrast", &PostProcessComponent::Contrast, Attr::Range{ 0.0, 2.0 })
			.Field("Saturation", &PostProcessComponent::Saturation, Attr::Range{ 0.0, 2.0 })
			.Field("Temperature", &PostProcessComponent::Temperature, Attr::Range{ -1.0, 1.0 })
			.Field("Tint", &PostProcessComponent::Tint, Attr::Range{ -1.0, 1.0 });
	}
}
