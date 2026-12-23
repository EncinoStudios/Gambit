#include <doctest/doctest.h>

#include "Renderer/EnvironmentTestSupport.h"
#include "Renderer/RendererTestSupport.h"
#include "TestSupport.h"
#include "TestUtils/Golden.h"
#include "TestUtils/GpuTest.h"

#include "Gambit/RHI/GraphicsDevice.h"
#include "Gambit/Renderer/EnvironmentMap.h"
#include "Gambit/Renderer/RenderResources.h"

#include <array>
#include <chrono>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr double Pi = std::numbers::pi;

	Ref<EnvironmentMap> MakeEnvironment(Image image, uint32_t cubeSize)
	{
		Result<Ref<EnvironmentMap>> environment = EnvironmentMap::Create(std::move(image), { cubeSize });
		REQUIRE_MESSAGE(environment.HasValue(), (environment ? "" : environment.GetError().Message));
		return *environment;
	}

	GpuEnvironment Bake(RenderResources& resources, const EnvironmentMap& environment)
	{
		Result<GpuEnvironment> baked = resources.CreateEnvironment(environment, "test environment");
		REQUIRE_MESSAGE(baked.HasValue(), (baked ? "" : baked.GetError().Message));
		return std::move(*baked);
	}

	Image ReadFace(GraphicsDevice& device, nvrhi::ITexture* texture, uint32_t level, uint32_t face)
	{
		Result<Image> image = device.ReadbackTexture(texture, level, face);
		REQUIRE_MESSAGE(image.HasValue(), (image ? "" : image.GetError().Message));
		return std::move(*image);
	}

	// The largest difference of any texel of a level from `expected` of its direction.
	float WorstTexel(
		GraphicsDevice& device, const GpuEnvironment& environment, uint32_t level,
		const std::function<glm::vec3(const glm::vec3&)>& expected)
	{
		float worst = 0.0f;
		for (uint32_t face = 0; face < 6; ++face)
		{
			const Image image = ReadFace(device, environment.Radiance, level, face);
			const auto size = static_cast<float>(image.GetWidth());
			for (uint32_t y = 0; y < image.GetHeight(); ++y)
			{
				for (uint32_t x = 0; x < image.GetWidth(); ++x)
				{
					const glm::vec3 direction = CubeFaceDirection(
						face, 2.0f * (static_cast<float>(x) + 0.5f) / size - 1.0f,
						2.0f * (static_cast<float>(y) + 0.5f) / size - 1.0f);
					const glm::vec3 difference = glm::abs(glm::vec3(image.GetPixel(x, y)) - expected(direction));
					worst = std::max({ worst, difference.r, difference.g, difference.b });
				}
			}
		}
		return worst;
	}

	// The mean of cos(angle between L and N) that the prefilter of a roughness sees, weighted as it weighs its
	// samples: half vectors with the density D(h) cos(h), L mirrored about them, weight NoL over the upper hemisphere.
	// Integrated numerically over the half vector's angle.
	double PrefilteredCosine(double roughness)
	{
		const double alpha2 = std::pow(roughness, 4.0);
		double weighted = 0.0;
		double weight = 0.0;
		constexpr int Steps = 200000;
		for (int step = 0; step < Steps; ++step)
		{
			const double theta = (step + 0.5) * (Pi / 4.0) / Steps; // NoL = cos(2 theta) > 0
			const double f = std::cos(theta) * std::cos(theta) * (alpha2 - 1.0) + 1.0;
			const double density = alpha2 / (Pi * f * f) * std::cos(theta) * std::sin(theta);
			const double NoL = std::cos(2.0 * theta);
			weighted += density * NoL * NoL;
			weight += density * NoL;
		}
		return weighted / weight;
	}

	// The split-sum factors (A, B) by quadrature over the hemisphere of light directions: the definition, with none of
	// the sampling the shader uses. D (GGX) times the height-correlated visibility times NoL, split by Schlick's term.
	glm::dvec2 ReferenceBrdf(double NoV, double roughness)
	{
		const double alpha = roughness * roughness;
		const double a2 = alpha * alpha;
		const glm::dvec3 V(std::sqrt(1.0 - NoV * NoV), 0.0, NoV);
		glm::dvec2 sum(0.0);
		constexpr int Thetas = 768;
		constexpr int Phis = 768;
		for (int i = 0; i < Thetas; ++i)
		{
			const double NoL = (i + 0.5) / Thetas; // uniform in cos(theta): equal solid angles
			const double sine = std::sqrt(1.0 - NoL * NoL);
			for (int j = 0; j < Phis; ++j)
			{
				const double phi = (j + 0.5) * Pi / Phis; // symmetric in phi: half the circle, counted twice
				const glm::dvec3 L(sine * std::cos(phi), sine * std::sin(phi), NoL);
				const glm::dvec3 H = glm::normalize(V + L);
				const double f = H.z * H.z * (a2 - 1.0) + 1.0;
				const double D = a2 / (Pi * f * f);
				const double visibility =
					0.5 / (NoL * std::sqrt(NoV * NoV * (1.0 - a2) + a2) + NoV * std::sqrt(NoL * NoL * (1.0 - a2) + a2));
				const double fresnel = std::pow(1.0 - glm::dot(V, H), 5.0);
				sum += D * visibility * NoL * glm::dvec2(1.0 - fresnel, fresnel);
			}
		}
		// d(omega) = d(cos theta) d(phi), over both halves of the circle.
		return sum * (2.0 * (1.0 / Thetas) * (Pi / Phis));
	}

	// A labelled environment: each cube face has its own colour, a light border and its name, drawn so that it reads
	// upright and unmirrored on the face.
	Image MakeLabelledEquirect(uint32_t height)
	{
		constexpr std::array<std::array<const char*, 5>, 4> Glyphs = { {
			{ "00000", "00100", "01110", "00100", "00000" }, // +
			{ "00000", "00000", "01110", "00000", "00000" }, // -
			{ "10001", "01010", "00100", "01010", "10001" }, // X
			{ "10001", "01010", "00100", "00100", "00100" }, // Y
		} };
		constexpr std::array<const char*, 5> Z = { "11111", "00010", "00100", "01000", "11111" };
		const std::array<glm::vec3, 6> colors = { glm::vec3(0.8f, 0.1f, 0.1f), glm::vec3(0.1f, 0.4f, 0.4f),
			                                      glm::vec3(0.1f, 0.6f, 0.1f), glm::vec3(0.4f, 0.1f, 0.4f),
			                                      glm::vec3(0.1f, 0.2f, 0.8f), glm::vec3(0.5f, 0.4f, 0.05f) };
		return MakeEquirect(height, [&](const glm::vec3& d) {
			const glm::vec3 a = glm::abs(d);
			uint32_t face = 0;
			float sc = 0.0f;
			float tc = 0.0f;
			float ma = 0.0f;
			if (a.x >= a.y && a.x >= a.z)
			{
				face = d.x > 0.0f ? 0 : 1;
				sc = d.x > 0.0f ? -d.z : d.z;
				tc = -d.y;
				ma = a.x;
			}
			else if (a.y >= a.z)
			{
				face = d.y > 0.0f ? 2 : 3;
				sc = d.x;
				tc = d.y > 0.0f ? d.z : -d.z;
				ma = a.y;
			}
			else
			{
				face = d.z > 0.0f ? 4 : 5;
				sc = d.z > 0.0f ? d.x : -d.x;
				tc = -d.y;
				ma = a.z;
			}
			const glm::vec2 st(sc / ma, tc / ma);
			if (std::max(std::abs(st.x), std::abs(st.y)) > 0.92f)
			{
				return glm::vec3(0.9f);
			}
			// Two glyphs of 5 x 5 cells in the middle of the face.
			const int column = static_cast<int>(std::floor((st.x + 0.55f) / 0.1f));
			const int row = static_cast<int>(std::floor((st.y + 0.25f) / 0.1f));
			if (row >= 0 && row < 5 && column >= 0 && column < 11 && column != 5)
			{
				const bool first = column < 5;
				const uint32_t axis = face / 2;
				const char* line = first ? Glyphs[face % 2][static_cast<size_t>(row)]
					: axis == 2          ? Z[static_cast<size_t>(row)]
										 : Glyphs[2 + axis][static_cast<size_t>(row)];
				if (line[first ? column : column - 6] == '1')
				{
					return glm::vec3(1.0f);
				}
			}
			return colors[face];
		});
	}
}

TEST_CASE("Renderer: equirectangular images map -Z to the middle, +X to its right and +Y to the top")
{
	CHECK(EquirectFromDirection({ 0.0f, 0.0f, -1.0f }).x == doctest::Approx(0.5f));
	CHECK(EquirectFromDirection({ 0.0f, 0.0f, -1.0f }).y == doctest::Approx(0.5f));
	CHECK(EquirectFromDirection({ 1.0f, 0.0f, 0.0f }).x == doctest::Approx(0.75f));
	CHECK(EquirectFromDirection({ 0.0f, 3.0f, 0.0f }).y == doctest::Approx(0.0f));
	for (const glm::vec3& direction : { glm::vec3(0.3f, -0.5f, 0.7f), glm::vec3(-0.9f, 0.1f, -0.2f) })
	{
		const glm::vec3 back = DirectionFromEquirect(EquirectFromDirection(direction));
		CHECK(glm::distance(back, glm::normalize(direction)) < 1e-5f);
	}
}

TEST_CASE("Renderer: the SH9 irradiance of analytic environments")
{
	const glm::vec3 color(0.25f, 1.0f, 3.0f);
	const IrradianceSH9 constant = ProjectIrradiance(MakeEquirect(64, [&](const glm::vec3&) { return color; }));
	// Light from the upper hemisphere only: a surface receives (1 + cos(tilt)) / 2 of it, which bands 0 to 2 hold
	// exactly (the step's second band vanishes).
	const IrradianceSH9 sky =
		ProjectIrradiance(MakeEquirect(128, [](const glm::vec3& d) { return glm::vec3(d.y > 0.0f ? 1.0f : 0.0f); }));
	for (const glm::vec3& normal :
	     { glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f),
	       glm::normalize(glm::vec3(1.0f, 1.0f, -1.0f)), glm::normalize(glm::vec3(-0.2f, -0.7f, 0.4f)) })
	{
		CHECK(glm::distance(EvaluateIrradiance(constant, normal), color) < 2e-3f * glm::length(color));
		CHECK(EvaluateIrradiance(sky, normal).r == doctest::Approx(0.5f * (1.0f + normal.y)).epsilon(0.005));
	}
}

TEST_CASE("Renderer: the irradiance of a small bright sun does not ring")
{
	// A sky of 0.5 with a sun of 1.7 degrees that gives 40 times the light of the sky.
	const glm::vec3 sun = glm::normalize(glm::vec3(0.3f, 0.6f, 0.5f));
	const auto radiance = [&](float sunValue) {
		return [&sun, sunValue](const glm::vec3& d) {
			return glm::dot(d, sun) > std::cos(0.03f) ? glm::vec3(1.0f, 0.9f, 0.7f) * sunValue
													  : glm::vec3(0.5f, 0.6f, 0.8f);
		};
	};
	const IrradianceSH9 raw = ProjectIrradiance(MakeEquirect(128, radiance(30000.0f)));
	const IrradianceSH9 clean = RemoveRinging(raw);
	CHECK(MakeEnvironment(MakeEquirect(128, radiance(30000.0f)), 16)->GetIrradiance() == clean);
	CHECK(clean[0] == raw[0]); // the average stays
	float rawDarkest = std::numeric_limits<float>::max();
	glm::vec3 darkest(std::numeric_limits<float>::max());
	for (uint32_t index = 0; index < 5000; ++index)
	{
		const float y = 1.0f - 2.0f * (static_cast<float>(index) + 0.5f) / 5000.0f;
		const float angle = 2.0f * static_cast<float>(Pi) * std::fmod(static_cast<float>(index) * 0.7548777f, 1.0f);
		const float radius = std::sqrt(1.0f - y * y);
		const glm::vec3 normal(radius * std::cos(angle), y, radius * std::sin(angle));
		rawDarkest = std::min(rawDarkest, EvaluateIrradiance(raw, normal).r);
		darkest = glm::min(darkest, EvaluateIrradiance(clean, normal));
	}
	CHECK(rawDarkest == 0.0f); // black, although the sky lights every side
	CHECK(darkest.r > 0.1f);
	CHECK(darkest.g > 0.1f);
	CHECK(darkest.b > 0.1f);
	// The sunny side keeps most of its light, and the light its direction.
	CHECK(EvaluateIrradiance(clean, sun).r > 0.75f * EvaluateIrradiance(raw, sun).r);

	// Nothing to do for a weaker sun and for a sky.
	const IrradianceSH9 weak = ProjectIrradiance(MakeEquirect(128, radiance(500.0f)));
	CHECK(RemoveRinging(weak) == weak);
	const IrradianceSH9 sky = ProjectIrradiance(CreateProceduralSky(256, 128));
	CHECK(RemoveRinging(sky) == sky);
	CHECK(RemoveRinging(IrradianceSH9{}) == IrradianceSH9{});
}

TEST_CASE("Renderer: environments keep finite, non-negative values a half float can hold")
{
	Image image(4, 2, ImageFormat::RGBA32F);
	image.SetPixel(0, 0, glm::vec4(std::numeric_limits<float>::quiet_NaN(), -1.0f, 1e9f, 1.0f));
	image.SetPixel(1, 0, glm::vec4(std::numeric_limits<float>::infinity(), 2.0f, 0.5f, 1.0f));
	const Ref<EnvironmentMap> environment = MakeEnvironment(image, 16);
	CHECK(environment->GetImage().GetPixel(0, 0) == glm::vec4(0.0f, 0.0f, MaxEnvironmentValue, 1.0f));
	CHECK(environment->GetImage().GetPixel(1, 0) == glm::vec4(0.0f, 2.0f, 0.5f, 1.0f));

	CHECK_FALSE(EnvironmentMap::Create(Image(4, 2, ImageFormat::RGBA8), {}).HasValue());
	CHECK_FALSE(EnvironmentMap::Create(Image(4, 2, ImageFormat::RGBA32F), { 100 }).HasValue());
	CHECK_FALSE(EnvironmentMap::Create(Image(4, 2, ImageFormat::RGBA32F), { 8 }).HasValue());
}

TEST_CASE("Renderer: .hdr files import as environments with their import settings")
{
	RendererProject project;
	ScopedLogCapture log;
	const Image image = MakeEquirect(8, [](const glm::vec3& d) { return glm::vec3(d.y > 0.0f ? 4.0f : 0.25f); });
	project.Directory.WriteFile("Assets/Sky.hdr", EncodeRadiance(image));
	project.Directory.WriteFile("Assets/Broken.hdr", "#?RADIANCE\nnonsense");
	project.Assets.Scan();
	const AssetHandle handle = project.Assets.GetHandle("Assets/Sky.hdr");
	REQUIRE(handle.IsValid());

	Ref<EnvironmentMap> environment = project.Assets.GetAsset<EnvironmentMap>(handle);
	REQUIRE(environment != nullptr);
	CHECK(environment->GetImage().GetWidth() == 16);
	CHECK(environment->GetImage().GetPixel(3, 0).r == 4.0f);
	CHECK(environment->GetImage().GetPixel(3, 7).r == 0.25f);
	CHECK(environment->GetSettings().CubeSize == 512);
	CHECK(EvaluateIrradiance(environment->GetIrradiance(), { 0.0f, 1.0f, 0.0f }).r > 3.5f);

	REQUIRE(project.Assets.SetImportSettings(handle, Json::parse(R"({"CubeSize": 64})")).HasValue());
	REQUIRE(project.Assets.ReloadAsset(handle).HasValue());
	CHECK(project.Assets.GetAsset<EnvironmentMap>(handle)->GetSettings().CubeSize == 64);

	REQUIRE(project.Assets.SetImportSettings(handle, Json::parse(R"({"CubeSize": 65})")).HasValue());
	const Result<Ref<Asset>> odd = project.Assets.ReloadAsset(handle);
	REQUIRE_FALSE(odd.HasValue());
	CHECK(odd.GetError().Message.find("CubeSize must be a power of two") != std::string::npos);
	CHECK_FALSE(project.Assets.LoadAsset(project.Assets.GetHandle("Assets/Broken.hdr")).HasValue());

	// The built-in sky: bright towards the horizon, bluer overhead.
	const Ref<EnvironmentMap> sky = project.Assets.GetAsset<EnvironmentMap>(EnvironmentMap::SkyHandle);
	REQUIRE(sky != nullptr);
	const glm::vec3 up = EvaluateIrradiance(sky->GetIrradiance(), { 0.0f, 1.0f, 0.0f });
	const glm::vec3 down = EvaluateIrradiance(sky->GetIrradiance(), { 0.0f, -1.0f, 0.0f });
	CHECK(up.b > up.r);
	CHECK(up.g > 2.0f * down.g);
}

TEST_CASE("Renderer: damaged and odd .hdr files are refused or reported")
{
	RendererProject project;
	ScopedLogCapture log;
	const auto import = [&](const std::string& bytes) -> std::string {
		project.Directory.WriteFile("Assets/Env.hdr", bytes);
		project.Assets.Scan();
		const Result<Ref<Asset>> loaded = project.Assets.ReloadAsset(project.Assets.GetHandle("Assets/Env.hdr"));
		return loaded.HasValue() ? "" : loaded.GetError().Message;
	};
	const auto header = [](std::string_view size) {
		return "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n" + std::string(size) + "\n";
	};
	const std::string flat = EncodeRadiance(MakeEquirect(8, [](const glm::vec3&) { return glm::vec3(1.0f); }));
	CHECK(import(flat).empty());
	CHECK(import(flat.substr(0, flat.size() - 1)).find("truncated") != std::string::npos);
	CHECK(import(flat.substr(0, flat.size() / 2)).find("truncated") != std::string::npos);

	// Run-length encoded: per row 2, 2, the width and four runs of equal bytes.
	const auto row = [](int width) {
		std::string bytes = { 2, 2, static_cast<char>(width >> 8), static_cast<char>(width & 0xff) };
		for (const int value : { 128, 128, 128, 129 })
		{
			bytes += { static_cast<char>(128 + width), static_cast<char>(value) };
		}
		return bytes;
	};
	std::string encoded = header("-Y 32 +X 64");
	for (int y = 0; y < 32; ++y)
	{
		encoded += row(64);
	}
	CHECK(import(encoded).empty());
	const Ref<EnvironmentMap> environment =
		project.Assets.GetAsset<EnvironmentMap>(project.Assets.GetHandle("Assets/Env.hdr"));
	REQUIRE(environment != nullptr);
	CHECK(environment->GetImage().GetPixel(63, 31).r == 1.0f);
	CHECK(import(encoded.substr(0, encoded.size() - 12)).find("truncated") != std::string::npos); // a row less
	CHECK(import(encoded.substr(0, encoded.size() - 1)).find("truncated") != std::string::npos);
	// Runs cut short in the middle, with enough bytes for the smallest file of the size.
	std::string damaged = encoded;
	damaged[header("-Y 32 +X 64").size() + 12 * 5] = 7; // row 5 does not start like one
	CHECK_FALSE(import(damaged).empty());

	// Sizes that are not there, and one that would take 64 GB.
	CHECK_FALSE(import(header("-Y 0 +X 0")).empty());
	CHECK_FALSE(import(header("-Y -4 +X 8")).empty());
	CHECK_FALSE(import(header("-Y 4 +X -8") + std::string(200, 'x')).empty());
	CHECK(import(header("-Y 32000 +X 64000")).find("truncated") != std::string::npos);
	CHECK(import(header("-Y 16000 +X 32000") + std::string(1000, 'x')).find("truncated") != std::string::npos);
	CHECK_FALSE(import(header("-Y 99999999999 +X 99999999999")).empty());
	CHECK_FALSE(import(header("+Y 4 +X 8") + std::string(200, 'x')).empty());
	CHECK_FALSE(import("").empty());

	// Another shape loads (stretched over the sphere) with a warning.
	CHECK_FALSE(log.Contains(LogLevel::Warn, "twice as wide as high"));
	CHECK(import(header("-Y 4 +X 4") + std::string(64, static_cast<char>(128))).empty());
	CHECK(log.Contains(LogLevel::Warn, "twice as wide as high"));
}

TEST_CASE("Renderer: a baked cubemap holds the environment's directions on every face" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RendererProject project;
	RenderResources resources(device, project.Assets);
	const auto encode = [](const glm::vec3& d) { return d * 0.5f + 0.5f; };
	const GpuEnvironment baked = Bake(resources, *MakeEnvironment(MakeEquirect(256, encode), 64));
	REQUIRE(baked.CubeSize == 64);
	REQUIRE(baked.LevelCount == EnvironmentBaker::PrefilterLevels);
	// Level 0 is the environment itself.
	CHECK(WorstTexel(device, baked, 0, encode) < 0.008f);

	// Level n is the environment seen through the GGX lobe of roughness n / 5. For this environment (linear in the
	// direction) symmetry gives the result: the mean cosine of the lobe scales the direction.
	for (uint32_t level = 1; level < baked.LevelCount; ++level)
	{
		CAPTURE(level);
		const auto k = static_cast<float>(PrefilteredCosine(level / 5.0));
		CHECK(WorstTexel(device, baked, level, [&](const glm::vec3& d) { return d * (0.5f * k) + 0.5f; }) < 0.02f);
	}
}

TEST_CASE("Renderer: a small sun keeps its energy and shape at every roughness" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RendererProject project;
	RenderResources resources(device, project.Assets);
	const glm::vec3 sun = glm::normalize(glm::vec3(0.3f, 0.6f, 0.5f));
	const Image image = MakeEquirect(
		256, [&](const glm::vec3& d) { return glm::vec3(glm::dot(d, sun) > std::cos(0.0175f) ? 60000.0f : 0.5f); });
	double sunIrradiance = 0.0; // facing it
	for (uint32_t y = 0; y < image.GetHeight(); ++y)
	{
		const double solidAngle = 2.0 * Pi / image.GetWidth()
			* (std::cos(Pi * y / image.GetHeight()) - std::cos(Pi * (y + 1) / image.GetHeight()));
		for (uint32_t x = 0; x < image.GetWidth(); ++x)
		{
			const float value = image.GetPixel(x, y).r;
			sunIrradiance += value > 1.0f ? value * solidAngle : 0.0;
		}
	}
	const GpuEnvironment baked = Bake(resources, *MakeEnvironment(image, 128));
	// The first levels hold the sun in a few texels, whose size the comparison would measure.
	for (uint32_t level = 3; level < baked.LevelCount; ++level)
	{
		CAPTURE(level);
		const double alpha = std::pow(level / 5.0, 2.0);
		// The density of the lobe's directions, D / 4, weighted by their cosine.
		const auto lobe = [&](double cosine) {
			const double f = 0.5 * (1.0 + cosine) * (alpha * alpha - 1.0) + 1.0;
			return cosine > 0.0 ? alpha * alpha / (4.0 * Pi * f * f) * cosine : 0.0;
		};
		double norm = 0.0;
		constexpr int Steps = 20000;
		for (int step = 0; step < Steps; ++step)
		{
			norm += lobe((step + 0.5) / Steps) * 2.0 * Pi / Steps;
		}
		const auto expected = [&](const glm::vec3& d) {
			return glm::vec3(static_cast<float>(0.5 + sunIrradiance * lobe(glm::dot(d, sun)) / norm));
		};
		CHECK(WorstTexel(device, baked, level, expected) < 0.12f * expected(sun).r);
	}
}

TEST_CASE("Renderer: a cube much smaller than its image misses no light" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RendererProject project;
	RenderResources resources(device, project.Assets);
	// One bright texel of 2048 x 1024, and a cube with 16 texels per face: 32 texels of the image per texel of the
	// cube.
	Image image(2048, 1024, ImageFormat::RGBA32F);
	image.SetPixel(1301, 377, glm::vec4(60000.0f, 60000.0f, 60000.0f, 1.0f));
	const double expected = 60000.0 * 2.0 * Pi / 2048 * (std::cos(Pi * 377 / 1024) - std::cos(Pi * 378 / 1024));
	const GpuEnvironment baked = Bake(resources, *MakeEnvironment(image, 16));
	double sum = 0.0;
	for (uint32_t face = 0; face < 6; ++face)
	{
		const Image texels = ReadFace(device, baked.Radiance, 0, face);
		for (uint32_t y = 0; y < 16; ++y)
		{
			for (uint32_t x = 0; x < 16; ++x)
			{
				const double s = 2.0 * (x + 0.5) / 16.0 - 1.0;
				const double t = 2.0 * (y + 0.5) / 16.0 - 1.0;
				sum += texels.GetPixel(x, y).r * 4.0 / 256.0 / std::pow(1.0 + s * s + t * t, 1.5);
			}
		}
	}
	CHECK(sum == doctest::Approx(expected).epsilon(0.15)); // the point samples' spacing against one texel
}

TEST_CASE("Renderer: a constant environment bakes to the same constant" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RendererProject project;
	RenderResources resources(device, project.Assets);
	const glm::vec3 color(2.0f, 0.5f, 0.125f);
	const GpuEnvironment baked =
		Bake(resources, *MakeEnvironment(MakeEquirect(32, [&](const glm::vec3&) { return color; }), 16));
	CHECK(baked.LevelCount == 5); // a 16 texel cube has five levels
	for (uint32_t level = 0; level < baked.LevelCount; ++level)
	{
		CHECK(WorstTexel(device, baked, level, [&](const glm::vec3&) { return color; }) < 0.005f);
	}
	CHECK(glm::distance(EvaluateIrradiance(baked.Irradiance, { 0.6f, 0.0f, 0.8f }), color) < 0.01f);
}

TEST_CASE("Renderer: the cube faces of a labelled environment" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RendererProject project;
	RenderResources resources(device, project.Assets);
	const GpuEnvironment baked = Bake(resources, *MakeEnvironment(MakeLabelledEquirect(512), 64));
	// The faces unfolded around +Z:  .  +Y  .  .   /  -X  +Z  +X  -Z  /  .  -Y  .  .
	constexpr std::array<glm::uvec2, 6> Cells = { glm::uvec2(2, 1), glm::uvec2(0, 1), glm::uvec2(1, 0),
		                                          glm::uvec2(1, 2), glm::uvec2(1, 1), glm::uvec2(3, 1) };
	Image cross(4 * 64, 3 * 64, ImageFormat::RGBA16F);
	for (uint32_t face = 0; face < 6; ++face)
	{
		const Image image = ReadFace(device, baked.Radiance, 0, face);
		for (uint32_t y = 0; y < 64; ++y)
		{
			for (uint32_t x = 0; x < 64; ++x)
			{
				cross.SetPixel(Cells[face].x * 64 + x, Cells[face].y * 64 + y, image.GetPixel(x, y));
			}
		}
	}
	CheckGolden("EnvironmentCubeFaces", ConvertImage(cross, ImageFormat::RGBA8, TransferFunction::Srgb));
}

TEST_CASE("Renderer: the BRDF table matches the integral it stands for" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RendererProject project;
	RenderResources resources(device, project.Assets);
	Result<Image> read = device.ReadbackTexture(resources.GetBrdfLut());
	REQUIRE(read.HasValue());
	const Image lut = std::move(*read);
	REQUIRE(lut.GetWidth() == EnvironmentBaker::BrdfLutSize);
	// Every renderer on the device uses the same one.
	RenderResources others(device, project.Assets);
	CHECK(others.GetBrdfLut() == resources.GetBrdfLut());
	const auto center = [](uint32_t texel) { return (texel + 0.5) / EnvironmentBaker::BrdfLutSize; };

	// A mirror (the first row) splits the reflection by Schlick's term alone.
	for (const uint32_t x : { 3u, 64u, 160u, 255u })
	{
		const double fresnel = std::pow(1.0 - center(x), 5.0);
		CHECK(lut.GetPixel(x, 0).r == doctest::Approx(1.0 - fresnel).epsilon(0.003));
		CHECK(lut.GetPixel(x, 0).g == doctest::Approx(fresnel).epsilon(0.003));
	}
	// Rough surfaces, grazing to head on.
	for (const uint32_t y : { 64u, 128u, 255u })
	{
		for (const uint32_t x : { 12u, 64u, 128u, 242u })
		{
			CAPTURE(x);
			CAPTURE(y);
			const glm::dvec2 reference = ReferenceBrdf(center(x), center(y));
			CHECK(std::abs(lut.GetPixel(x, y).r - reference.x) < 0.006);
			CHECK(std::abs(lut.GetPixel(x, y).g - reference.y) < 0.006);
		}
	}
}

TEST_CASE("Renderer: environments are baked once and failures reported" * doctest::test_suite("gpu"))
{
	GB_GPU_TEST(device);
	RendererProject project;
	ScopedLogCapture log;
	RenderResources resources(device, project.Assets);
	const auto start = std::chrono::steady_clock::now();
	const GpuEnvironment* sky = resources.GetEnvironment(EnvironmentMap::SkyHandle);
	MESSAGE(
		"the procedural sky baked in ",
		std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), " ms");
	REQUIRE(sky != nullptr);
	CHECK(sky->CubeSize == 128);
	CHECK(resources.GetEnvironment(EnvironmentMap::SkyHandle) == sky);
	CHECK(resources.GetEnvironment(AssetHandle(0x123456)) == nullptr);
	CHECK(resources.GetEnvironment(AssetHandle(0x123456)) == nullptr);
	CHECK(log.Contains(LogLevel::Error, "there is no such asset"));
}
