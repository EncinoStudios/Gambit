#include <doctest/doctest.h>

#include "Gambit/Core/FileSystem.h"
#include "Gambit/Renderer/VertexCache.h"

#include <array>

using namespace Gambit;

// The cache of GambitTests/Assets/VertexCache is what tools/gvcache.py made of OBJ files (in centimetres, +Z up, with
// shared corners) for a glTF square whose two triangles have their own corners (tools/gen_test_vertex_cache.py).
TEST_CASE("Renderer: a vertex cache written by tools/gvcache.py holds what the tool's files do")
{
	const Result<Buffer> file =
		FileSystem::ReadBinary(std::filesystem::path(GB_TEST_ASSETS_DIR) / "VertexCache/Square.gvcache");
	REQUIRE(file.HasValue());
	const std::span<const std::byte> bytes = file->View().Bytes();
	const Result<Ref<VertexCache>> parsed = VertexCache::Parse({ bytes.begin(), bytes.end() });
	const std::string problem = parsed.HasValue() ? std::string() : parsed.GetError().Message;
	REQUIRE_MESSAGE(parsed.HasValue(), problem);
	const VertexCache& cache = **parsed;
	CHECK(cache.GetVertexCount() == 6);
	CHECK(cache.GetFrameCount() == 2);
	CHECK(cache.GetFrameRate() == 2.0f);

	const std::array<glm::vec3, 4> corners = { glm::vec3(0, 0, 0), glm::vec3(1, 0, 0), glm::vec3(1, 1, 0),
		                                       glm::vec3(0, 1, 0) };
	const std::array<uint32_t, 6> corner = { 0, 1, 2, 0, 2, 3 };
	VertexCacheFrame frame;
	cache.DecodeFrame(0, frame);
	for (uint32_t vertex = 0; vertex < 6; ++vertex)
	{
		const glm::vec3 expected = corner[vertex] == 2 ? glm::vec3(1, 1, 0.5f) : corners[corner[vertex]];
		CHECK(glm::distance(frame.GetPosition(vertex), expected) < 1e-4f);
		CHECK(glm::length(frame.GetNormal(vertex)) == doctest::Approx(1.0f));
	}
	// The raised corner tilts its triangles; the two vertices of a shared corner keep one normal.
	CHECK(glm::distance(frame.GetNormal(0), frame.GetNormal(3)) < 1e-4f);
	CHECK(glm::distance(frame.GetNormal(2), frame.GetNormal(4)) < 1e-4f);
	CHECK(frame.GetNormal(2).z < 0.99f);
	cache.DecodeFrame(1, frame);
	for (uint32_t vertex = 0; vertex < 6; ++vertex)
	{
		CHECK(glm::distance(frame.GetPosition(vertex), corners[corner[vertex]] + glm::vec3(0, 2, 0)) < 1e-4f);
		CHECK(glm::distance(frame.GetNormal(vertex), glm::vec3(0, 0, 1)) < 1e-4f);
	}
}
