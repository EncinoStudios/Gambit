#pragma once

#include "Gambit/Asset/Asset.h"
#include "Gambit/Asset/IAssetImporter.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Math/Math.h"
#include "Gambit/RHI/Image.h"

#include <array>
#include <cstdint>

namespace Gambit
{
	class AssetManager;
	class TypeRegistry;

	// How a .hdr file is imported: the ImportSettings of its .meta file, the reflected struct
	// "EnvironmentImportSettings".
	struct EnvironmentImportSettings
	{
		// Texels per side of a face of the cubemap the environment is turned into: a power of two.
		uint32_t CubeSize = 512;

		friend bool operator==(const EnvironmentImportSettings&, const EnvironmentImportSettings&) = default;
	};

	inline constexpr uint32_t MinEnvironmentCubeSize = 16;
	inline constexpr uint32_t MaxEnvironmentCubeSize = 2048;

	// The largest value an environment keeps: what a half float holds.
	inline constexpr float MaxEnvironmentValue = 65504.0f;

	// Diffuse irradiance as nine spherical harmonic coefficients (bands 0 to 2), already convolved with the cosine
	// lobe and divided by pi: evaluated in the direction of a normal they give the radiance a white Lambertian surface
	// reflects, so a constant environment of value c gives c.
	using IrradianceSH9 = std::array<glm::vec3, 9>;

	// Equirectangular images map the sphere of directions like this (D-048): u = 0.5 looks along -Z and grows to the
	// right (+X at u = 0.75), v = 0 (the top row) is straight up. `direction` needs not be normalized.
	[[nodiscard]] glm::vec2 EquirectFromDirection(const glm::vec3& direction);
	[[nodiscard]] glm::vec3 DirectionFromEquirect(glm::vec2 uv);

	// The real spherical harmonics of bands 0 to 2 in the unit direction `n`, in the order of IrradianceSH9.
	[[nodiscard]] std::array<float, 9> EvaluateSHBasis(const glm::vec3& n);
	// The irradiance (divided by pi) of an RGBA32F equirectangular image, each texel weighted by its solid angle.
	[[nodiscard]] IrradianceSH9 ProjectIrradiance(const Image& equirect);
	[[nodiscard]] glm::vec3 EvaluateIrradiance(const IrradianceSH9& irradiance, const glm::vec3& n);
	// Three bands ring around a small bright sun: the side of a surface that faces away from it goes negative (black)
	// although the sky lights it. This fades the higher bands just enough to keep every direction above a part of the
	// least irradiance a kernel that never rings gives (D-066). Environments that do not ring come back unchanged.
	[[nodiscard]] IrradianceSH9 RemoveRinging(const IrradianceSH9& irradiance);

	// An environment (D-033, D-048): the light arriving from every direction, as an equirectangular RGBA32F image of
	// finite, non-negative linear values, with its diffuse irradiance. The renderer turns it into cubemaps on the GPU
	// (RenderResources).
	class EnvironmentMap final : public Asset
	{
	public:
		static constexpr AssetType StaticType = AssetType::Environment;
		// The built-in procedural sky (D-039): what a scene's environment shows when no file is assigned.
		static constexpr AssetHandle SkyHandle{ 0x0000000000000401ull };

		// Values that are not finite or negative become 0, larger ones than MaxEnvironmentValue are clamped to it.
		[[nodiscard]] static Result<Ref<EnvironmentMap>>
		Create(Image equirect, const EnvironmentImportSettings& settings);

		[[nodiscard]] AssetType GetType() const noexcept override { return StaticType; }

		[[nodiscard]] const Image& GetImage() const noexcept { return m_Image; }
		[[nodiscard]] const EnvironmentImportSettings& GetSettings() const noexcept { return m_Settings; }
		[[nodiscard]] const IrradianceSH9& GetIrradiance() const noexcept { return m_Irradiance; }

	private:
		EnvironmentMap(Image image, const EnvironmentImportSettings& settings);

		Image m_Image;
		EnvironmentImportSettings m_Settings;
		IrradianceSH9 m_Irradiance{};
	};

	// An analytic sky: a blue zenith fading to a bright horizon over a dim warm ground, without a sun (that is a
	// DirectionalLight's job). Width must be twice the height.
	[[nodiscard]] Image CreateProceduralSky(uint32_t width, uint32_t height);

	// Loads .hdr (Radiance RGBE) files as EnvironmentMap, through the VFS.
	class EnvironmentImporter final : public IAssetImporter
	{
	public:
		[[nodiscard]] AssetType GetType() const noexcept override { return AssetType::Environment; }
		[[nodiscard]] Result<Ref<Asset>> Load(const AssetLoadContext& context) const override;
	};

	// Registers the struct "EnvironmentImportSettings".
	void RegisterEnvironmentTypes(TypeRegistry& registry);
	// Registers the importer and the built-in sky.
	void RegisterEnvironmentAssets(AssetManager& manager);
}
