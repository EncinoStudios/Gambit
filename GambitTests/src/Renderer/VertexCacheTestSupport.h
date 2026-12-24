#pragma once

#include "Renderer/RendererTestSupport.h"

#include "Gambit/Math/Random.h"
#include "Gambit/Renderer/VertexCache.h"

#include <doctest/doctest.h>

#include <vector>

namespace Gambit::Tests
{
	// A cache in which vertex v of frame f is at (v, f, 0) and points along +Z.
	inline std::vector<std::byte> MakeTestCache(uint32_t vertices, uint32_t frames, float frameRate)
	{
		std::vector<glm::vec3> positions;
		for (uint32_t frame = 0; frame < frames; ++frame)
		{
			for (uint32_t vertex = 0; vertex < vertices; ++vertex)
			{
				positions.emplace_back(static_cast<float>(vertex), static_cast<float>(frame), 0.0f);
			}
		}
		const std::vector<glm::vec3> normals(positions.size(), glm::vec3(0.0f, 0.0f, 1.0f));
		const Result<std::vector<std::byte>> file = EncodeVertexCache(vertices, frameRate, positions, normals);
		REQUIRE(file.HasValue());
		return *file;
	}
}
