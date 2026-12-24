#include "Renderer/VertexCacheTestSupport.h"

#include "Gambit/Renderer/VertexCache.h"

#include <doctest/doctest.h>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	std::vector<std::byte> ValidFile()
	{
		return MakeTestCache(4, 3, 30.0f);
	}

	void Fails(std::vector<std::byte> file, std::string_view what)
	{
		const Result<Ref<VertexCache>> cache = VertexCache::Parse(std::move(file));
		REQUIRE_FALSE(cache.HasValue());
		CHECK_MESSAGE(cache.GetError().Message.find(what) != std::string::npos, cache.GetError().Message);
	}

	void Patch(std::vector<std::byte>& file, size_t offset, uint32_t value)
	{
		for (size_t index = 0; index < 4; ++index)
		{
			file[offset + index] = static_cast<std::byte>(value >> (8 * index));
		}
	}
}

TEST_CASE("Renderer: a vertex cache is within half a step of 16 bits of what was encoded")
{
	Random random(7);
	constexpr uint32_t Vertices = 1000;
	constexpr uint32_t Frames = 5;
	std::vector<glm::vec3> positions;
	std::vector<glm::vec3> normals;
	for (uint32_t index = 0; index < Vertices * Frames; ++index)
	{
		positions.emplace_back(
			random.RangeFloat(-3.0f, 5.0f), random.RangeFloat(0.0f, 0.001f), random.RangeFloat(100.0f, 400.0f));
		const glm::vec3 direction(random.RangeFloat(-1, 1), random.RangeFloat(-1, 1), random.RangeFloat(-1, 1));
		normals.push_back(glm::normalize(direction));
	}
	normals[0] = glm::vec3(0, 0, -1);
	normals[1] = glm::vec3(0.0f);
	const Result<std::vector<std::byte>> file = EncodeVertexCache(Vertices, 24.0f, positions, normals);
	REQUIRE(file.HasValue());
	const Result<Ref<VertexCache>> cache = VertexCache::Parse(*file);
	REQUIRE(cache.HasValue());
	CHECK((*cache)->GetVertexCount() == Vertices);
	CHECK((*cache)->GetFrameCount() == Frames);
	CHECK((*cache)->GetFrameRate() == 24.0f);
	VertexCacheFrame frame;
	float worstAngle = 0.0f;
	for (uint32_t index = 0; index < Frames; ++index)
	{
		(*cache)->DecodeFrame(index, frame);
		const AABB& bounds = (*cache)->GetFrameBounds(index);
		const glm::vec3 allowed = (bounds.Max - bounds.Min) / 131000.0f + glm::vec3(1e-4f);
		for (uint32_t vertex = 0; vertex < Vertices; ++vertex)
		{
			const size_t at = size_t{ index } * Vertices + vertex;
			const glm::vec3 error = glm::abs(frame.GetPosition(vertex) - positions[at]);
			REQUIRE((error.x <= allowed.x && error.y <= allowed.y && error.z <= allowed.z));
			if (at == 1)
			{
				CHECK(frame.GetNormal(vertex) == glm::vec3(0.0f, 0.0f, 1.0f));
				continue;
			}
			worstAngle = std::max(worstAngle, glm::length(frame.GetNormal(vertex) - normals[at]));
		}
	}
	CHECK(worstAngle < 1e-4f);
	// The same input, the same bytes.
	CHECK(*EncodeVertexCache(Vertices, 24.0f, positions, normals) == *file);
}

TEST_CASE("Renderer: the encoder refuses what a vertex cache cannot hold")
{
	const std::vector<glm::vec3> two(2, glm::vec3(1.0f));
	std::vector<glm::vec3> bad = two;
	bad[1].y = std::numeric_limits<float>::quiet_NaN();
	std::vector<glm::vec3> far = two;
	far[0].x = 2e6f;
	CHECK_FALSE(EncodeVertexCache(0, 30.0f, two, two).HasValue());
	CHECK_FALSE(EncodeVertexCache(3, 30.0f, two, two).HasValue());
	CHECK_FALSE(EncodeVertexCache(2, 0.0f, two, two).HasValue());
	CHECK_FALSE(EncodeVertexCache(2, 1001.0f, two, two).HasValue());
	CHECK_FALSE(EncodeVertexCache(2, 30.0f, two, std::span<const glm::vec3>(two).first(1)).HasValue());
	CHECK_FALSE(EncodeVertexCache(2, 30.0f, bad, two).HasValue());
	CHECK_FALSE(EncodeVertexCache(2, 30.0f, two, bad).HasValue());
	CHECK_FALSE(EncodeVertexCache(2, 30.0f, far, two).HasValue());
	CHECK(EncodeVertexCache(2, 30.0f, two, two).HasValue());
}

TEST_CASE("Renderer: hostile vertex cache files are refused with the reason")
{
	const std::vector<std::byte> valid = ValidFile();
	REQUIRE(VertexCache::Parse(valid).HasValue());
	Fails({}, "GVCH");
	Fails({ valid.begin(), valid.begin() + 10 }, "GVCH");
	auto patched = [&valid](size_t offset, uint32_t value) {
		std::vector<std::byte> file = valid;
		Patch(file, offset, value);
		return file;
	};
	Fails(patched(0, 0), "GVCH");
	Fails(patched(4, 2), "version 2");
	Fails(patched(8, 0), "vertices");
	Fails(patched(8, 0xFFFFFFFFu), "vertices");
	Fails(patched(12, 0), "frames");
	Fails(patched(12, 0xFFFFFFFFu), "frames");
	Fails(patched(12, 100000), "table");
	Fails(patched(16, std::bit_cast<uint32_t>(0.0f)), "frame rate");
	Fails(patched(16, std::bit_cast<uint32_t>(std::numeric_limits<float>::quiet_NaN())), "frame rate");
	Fails(patched(20, 1), "reserved");
	// Many vertices in a small file: refused before anything of that size is allocated.
	std::vector<std::byte> bomb = patched(8, MaxVertexCacheVertices);
	Patch(bomb, 12, 100);
	bomb.resize(24 + 100 * 28 + 1000);
	Fails(std::move(bomb), "too much");
	Fails(patched(24, 0), "block of frame 0");
	Fails(patched(24, 0xFFFFFFFFu), "block of frame 0");
	Fails(patched(28, std::bit_cast<uint32_t>(std::numeric_limits<float>::infinity())), "bounds of frame 0");
	Fails(patched(28, std::bit_cast<uint32_t>(100.0f)), "bounds of frame 0"); // above the maximum
	Fails({ valid.begin(), valid.end() - 1 }, "frame 2");
	std::vector<std::byte> longer = valid;
	longer.push_back(std::byte{ 0 });
	Fails(std::move(longer), "follow the last frame");
	// Another vertex count than the blocks hold.
	Fails(patched(8, 5), "decompressed");
	std::vector<std::byte> broken = valid;
	std::fill(broken.end() - 8, broken.end(), std::byte{ 0xFF });
	Fails(std::move(broken), "frame 2 cannot be decompressed");
	// No bytes of any file crash the loader.
	Random random(3);
	for (int round = 0; round < 3000; ++round)
	{
		std::vector<std::byte> file = valid;
		for (int change = 0; change < 1 + round % 4; ++change)
		{
			file[random.RangeInt(0, static_cast<int32_t>(file.size()) - 1)] =
				static_cast<std::byte>(random.RangeInt(0, 255));
		}
		if (const Result<Ref<VertexCache>> cache = VertexCache::Parse(std::move(file)); cache.HasValue())
		{
			VertexCacheFrame frame;
			(*cache)->DecodeFrame((*cache)->GetFrameCount() - 1, frame);
		}
	}
}

TEST_CASE("Renderer: the sample of a vertex cache time wraps in a loop and stops at the ends otherwise")
{
	CHECK(GetVertexCacheDuration(4, 2.0f, true) == 2.0);
	CHECK(GetVertexCacheDuration(4, 2.0f, false) == 1.5);
	CHECK(GetVertexCacheDuration(1, 2.0f, false) == 0.0);
	const auto check = [](double time, bool loop, uint32_t from, uint32_t to, float blend) {
		CAPTURE(time);
		CAPTURE(loop);
		const VertexCacheSample sample = SampleVertexCache(time, 4, 2.0f, loop);
		CHECK(sample.From == from);
		CHECK(sample.To == to);
		CHECK(sample.Blend == doctest::Approx(blend));
	};
	check(0.0, true, 0, 1, 0.0f);
	check(0.25, true, 0, 1, 0.5f);
	check(1.75, true, 3, 0, 0.5f); // the last frame goes on to the first
	check(2.0, true, 0, 1, 0.0f);
	check(2.25, true, 0, 1, 0.5f);
	check(-0.25, true, 3, 0, 0.5f);
	check(1.75, false, 3, 3, 0.0f);
	check(5.0, false, 3, 3, 0.0f);
	check(-1.0, false, 0, 1, 0.0f);
	check(std::numeric_limits<double>::infinity(), true, 0, 0, 0.0f);
	CHECK(SampleVertexCache(3.0, 1, 30.0f, true).To == 0);
}
