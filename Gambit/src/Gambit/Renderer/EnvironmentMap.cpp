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
		// What is left of the ringing (RemoveRinging tests a finite set of directions); radiance is never negative.
		return glm::max(sum, glm::vec3(0.0f));
	}

	IrradianceSH9 RemoveRinging(const IrradianceSH9& irradiance)
	{
		// With these weights per band the irradiance is the environment under the kernel 3/16 (1 + cos)^2, which is
		// never negative and ignores what lies opposite.
		constexpr std::array<float, 9> Smooth = { 1.0f, 0.75f, 0.75f, 0.75f, 0.4f, 0.4f, 0.4f, 0.4f, 0.4f };
		constexpr uint32_t DirectionCount = 1024;
		// How dark the darkest direction may get, as a part of the smooth irradiance's darkest.
		constexpr float Floor = 0.25f;

		struct Sample
		{
			glm::vec3 Sharp{ 0.0f };
			glm::vec3 Smooth{ 0.0f };
		};
		std::array<Sample, DirectionCount> samples;
		glm::vec3 darkest(std::numeric_limits<float>::max());
		for (uint32_t index = 0; index < DirectionCount; ++index)
		{
			// A Fibonacci spiral: evenly spread directions.
			const float y = 1.0f - 2.0f * (static_cast<float>(index) + 0.5f) / static_cast<float>(DirectionCount);
			const float radius = std::sqrt(1.0f - y * y);
			const float angle = Pi * (1.0f + std::sqrt(5.0f)) * static_cast<float>(index);
			const std::array<float, 9> basis =
				EvaluateSHBasis(glm::vec3(radius * std::cos(angle), y, radius * std::sin(angle)));
			Sample& sample = samples[index];
			for (size_t coefficient = 0; coefficient < basis.size(); ++coefficient)
			{
				const glm::vec3 term = irradiance[coefficient] * basis[coefficient];
				sample.Sharp += term;
				sample.Smooth += term * Smooth[coefficient];
			}
			darkest = glm::min(darkest, sample.Smooth);
		}
		const glm::vec3 floor = Floor * glm::max(darkest, glm::vec3(0.0f));

		// The least fade with which every direction of every channel reaches its floor; one for all channels, so that
		// the light keeps its color.
		float fade = 0.0f;
		for (const Sample& sample : samples)
		{
			for (int channel = 0; channel < 3; ++channel)
			{
				const float missing = floor[channel] - sample.Sharp[channel];
				const float gain = sample.Smooth[channel] - sample.Sharp[channel];
				if (missing > 0.0f && gain > 0.0f)
				{
					fade = std::max(fade, std::min(missing / gain, 1.0f));
				}
			}
		}
		IrradianceSH9 result = irradiance;
		for (size_t coefficient = 0; coefficient < result.size(); ++coefficient)
		{
			result[coefficient] *= glm::mix(1.0f, Smooth[coefficient], fade);
		}
		return result;
	}

	EnvironmentMap::EnvironmentMap(Image image, const EnvironmentImportSettings& settings)
		: m_Image(std::move(image)), m_Settings(settings), m_Irradiance(RemoveRinging(ProjectIrradiance(m_Image)))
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
		if (image->GetWidth() != 2 * image->GetHeight())
		{
			context.Report.Warn(
				"",
				std::format(
					"an equirectangular image is twice as wide as high; this one is {}x{} and looks stretched",
					image->GetWidth(), image->GetHeight()));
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
