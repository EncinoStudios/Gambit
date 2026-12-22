#include "gbpch.h"

#include "Gambit/Renderer/EnvironmentMap.h"

#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Core/VFS.h"
#include "Gambit/Reflection/TypeRegistry.h"
#include "Gambit/Renderer/Texture.h"
#include "Gambit/Serialization/FieldSerializer.h"

#include <bit>
#include <numbers>

namespace Gambit
{
	namespace
	{
		constexpr float Pi = std::numbers::pi_v<float>;
		constexpr uint32_t SkyWidth = 256;
		constexpr uint32_t SkyCubeSize = 128; // the sky is smooth: more texels would add nothing

		const StructInfo& GetSettingsInfo(const TypeRegistry& types)
		{
			const Ref<const StructInfo> info = types.FindStruct<EnvironmentImportSettings>();
			GB_CORE_VERIFY(info != nullptr, "the TypeRegistry lacks the renderer types (RegisterEngineTypes)");
			return *info;
		}

		float Sanitize(float value) noexcept
		{
			return std::isfinite(value) && value > 0.0f ? std::min(value, MaxEnvironmentValue) : 0.0f;
		}
	}

	glm::vec2 EquirectFromDirection(const glm::vec3& direction)
	{
		const glm::vec3 d = glm::normalize(direction);
		const float u = std::atan2(d.x, -d.z) / (2.0f * Pi) + 0.5f;
		const float v = std::acos(glm::clamp(d.y, -1.0f, 1.0f)) / Pi;
		return { u, v };
	}

	glm::vec3 DirectionFromEquirect(glm::vec2 uv)
	{
		const float longitude = (uv.x - 0.5f) * 2.0f * Pi;
		const float polar = uv.y * Pi;
		return { std::sin(polar) * std::sin(longitude), std::cos(polar), -std::sin(polar) * std::cos(longitude) };
	}

	std::array<float, 9> EvaluateSHBasis(const glm::vec3& n)
	{
		return { 0.282095f,
			     0.488603f * n.y,
			     0.488603f * n.z,
			     0.488603f * n.x,
			     1.092548f * n.x * n.y,
			     1.092548f * n.y * n.z,
			     0.315392f * (3.0f * n.z * n.z - 1.0f),
			     1.092548f * n.x * n.z,
			     0.546274f * (n.x * n.x - n.y * n.y) };
	}

	IrradianceSH9 ProjectIrradiance(const Image& equirect)
	{
		GB_CORE_ASSERT(equirect.GetFormat() == ImageFormat::RGBA32F, "irradiance is projected from RGBA32F images");
		const uint32_t width = equirect.GetWidth();
		const uint32_t height = equirect.GetHeight();
		// Summed in double: millions of texels would lose the small ones in float.
		std::array<glm::dvec3, 9> sums{};
		std::vector<float> row(size_t(width) * 4);
		for (uint32_t y = 0; y < height; ++y)
		{
			// The exact solid angle of a texel of this row.
			const double top = std::numbers::pi * y / height;
			const double bottom = std::numbers::pi * (y + 1) / height;
			const double solidAngle = 2.0 * std::numbers::pi / width * (std::cos(top) - std::cos(bottom));
			std::memcpy(row.data(), equirect.GetRow(y).data(), row.size() * sizeof(float));
			for (uint32_t x = 0; x < width; ++x)
			{
				const std::array<float, 9> basis = EvaluateSHBasis(
					DirectionFromEquirect({ (static_cast<float>(x) + 0.5f) / static_cast<float>(width),
				                            (static_cast<float>(y) + 0.5f) / static_cast<float>(height) }));
				const glm::dvec3 radiance(row[size_t(x) * 4], row[size_t(x) * 4 + 1], row[size_t(x) * 4 + 2]);
				for (size_t index = 0; index < sums.size(); ++index)
				{
					sums[index] += radiance * (static_cast<double>(basis[index]) * solidAngle);
				}
			}
		}
		// The cosine lobe per band (pi, 2 pi / 3, pi / 4), divided by pi.
		constexpr std::array<double, 9> Lobe = { 1.0, 2.0 / 3.0, 2.0 / 3.0, 2.0 / 3.0, 0.25, 0.25, 0.25, 0.25, 0.25 };
		IrradianceSH9 result{};
		for (size_t index = 0; index < sums.size(); ++index)
		{
			result[index] = glm::vec3(sums[index] * Lobe[index]);
		}
		return result;
	}

	glm::vec3 EvaluateIrradiance(const IrradianceSH9& irradiance, const glm::vec3& n)
	{
		const std::array<float, 9> basis = EvaluateSHBasis(n);
		glm::vec3 sum(0.0f);
		for (size_t index = 0; index < basis.size(); ++index)
		{
			sum += irradiance[index] * basis[index];
		}
		// Two bands ring around very bright spots; radiance is never negative.
		return glm::max(sum, glm::vec3(0.0f));
	}

	EnvironmentMap::EnvironmentMap(Image image, const EnvironmentImportSettings& settings)
		: m_Image(std::move(image)), m_Settings(settings), m_Irradiance(ProjectIrradiance(m_Image))
	{}

	Result<Ref<EnvironmentMap>> EnvironmentMap::Create(Image equirect, const EnvironmentImportSettings& settings)
	{
		if (equirect.IsEmpty() || equirect.GetFormat() != ImageFormat::RGBA32F)
		{
			return Error("an environment needs a floating point (RGBA32F) image");
		}
		if (!std::has_single_bit(settings.CubeSize) || settings.CubeSize < MinEnvironmentCubeSize
		    || settings.CubeSize > MaxEnvironmentCubeSize)
		{
			return Error::Format(
				"CubeSize must be a power of two between {} and {}, not {}", MinEnvironmentCubeSize,
				MaxEnvironmentCubeSize, settings.CubeSize);
		}
		for (uint32_t y = 0; y < equirect.GetHeight(); ++y)
		{
			const std::span<std::byte> bytes = equirect.GetRow(y);
			for (size_t offset = 0; offset < bytes.size(); offset += sizeof(float))
			{
				float value = 0.0f;
				std::memcpy(&value, bytes.data() + offset, sizeof(float));
				value = Sanitize(value);
				std::memcpy(bytes.data() + offset, &value, sizeof(float));
			}
		}
		return Ref<EnvironmentMap>(new EnvironmentMap(std::move(equirect), settings));
	}

	Image CreateProceduralSky(uint32_t width, uint32_t height)
	{
		GB_CORE_ASSERT(width == 2 * height, "an equirectangular image is twice as wide as high");
		const glm::vec3 zenith(0.15f, 0.30f, 0.70f);
		const glm::vec3 horizon(0.75f, 0.82f, 0.90f);
		const glm::vec3 ground(0.18f, 0.16f, 0.14f);
		Image image(width, height, ImageFormat::RGBA32F);
		for (uint32_t y = 0; y < height; ++y)
		{
			const float up = std::cos(Pi * (static_cast<float>(y) + 0.5f) / static_cast<float>(height));
			const glm::vec3 color = up >= 0.0f ? glm::mix(horizon, zenith, std::sqrt(up))
											   : glm::mix(horizon, ground, glm::smoothstep(0.0f, 0.15f, -up));
			for (uint32_t x = 0; x < width; ++x)
			{
				image.SetPixel(x, y, glm::vec4(color, 1.0f));
			}
		}
		return image;
	}

	Result<Ref<Asset>> EnvironmentImporter::Load(const AssetLoadContext& context) const
	{
		EnvironmentImportSettings settings;
		if (Result<void> read = StructFromJson(
				GetSettingsInfo(context.Types), context.Metadata.ImportSettings, &settings, "/ImportSettings",
				context.Report);
		    !read)
		{
			return AddSource(AssetMetadata::GetMetaPath(context.Record.Path), read.GetError());
		}
		Result<Buffer> bytes = context.Vfs.ReadBinary(context.Record.Path);
		if (!bytes)
		{
			return bytes.GetError();
		}
		Result<Image> image = DecodeTextureImage(*bytes);
		if (!image)
		{
			return AddSource(context.Record.Path, image.GetError());
		}
		Result<Ref<EnvironmentMap>> environment = EnvironmentMap::Create(std::move(*image), settings);
		if (!environment)
		{
			return AddSource(context.Record.Path, environment.GetError());
		}
		return Ref<Asset>(std::move(*environment));
	}

	void RegisterEnvironmentTypes(TypeRegistry& registry)
	{
		registry.RegisterStruct<EnvironmentImportSettings>("EnvironmentImportSettings")
			.Field(
				"CubeSize", &EnvironmentImportSettings::CubeSize,
				Attr::Range{ MinEnvironmentCubeSize, MaxEnvironmentCubeSize },
				Attr::Tooltip{ "Texels per side of the cubemap faces, a power of two" });
	}

	void RegisterEnvironmentAssets(AssetManager& manager)
	{
		manager.RegisterImporter(CreateScope<EnvironmentImporter>());
		manager.RegisterBuiltinAsset(
			EnvironmentMap::SkyHandle, AssetType::Environment, "Environments/Sky", []() -> Ref<Asset> {
				Result<Ref<EnvironmentMap>> sky =
					EnvironmentMap::Create(CreateProceduralSky(SkyWidth, SkyWidth / 2), { SkyCubeSize });
				GB_CORE_VERIFY(sky.HasValue(), "{}", sky.GetError().Message);
				return std::move(*sky);
			});
	}
}
