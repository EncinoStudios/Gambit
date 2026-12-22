#pragma once

#include "Gambit/RHI/Image.h"
#include "Gambit/Renderer/EnvironmentMap.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace Gambit::Tests
{
	// An equirectangular RGBA32F image whose texels are `radiance` of the direction they see.
	inline Image MakeEquirect(uint32_t height, const std::function<glm::vec3(const glm::vec3&)>& radiance)
	{
		Image image(2 * height, height, ImageFormat::RGBA32F);
		for (uint32_t y = 0; y < height; ++y)
		{
			for (uint32_t x = 0; x < 2 * height; ++x)
			{
				const glm::vec2 uv(
					(static_cast<float>(x) + 0.5f) / static_cast<float>(2 * height),
					(static_cast<float>(y) + 0.5f) / static_cast<float>(height));
				image.SetPixel(x, y, glm::vec4(radiance(DirectionFromEquirect(uv)), 1.0f));
			}
		}
		return image;
	}

	// A Radiance (.hdr) file of an RGBA32F image, without run-length encoding.
	inline std::string EncodeRadiance(const Image& image)
	{
		std::string file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " + std::to_string(image.GetHeight()) + " +X "
			+ std::to_string(image.GetWidth()) + "\n";
		for (uint32_t y = 0; y < image.GetHeight(); ++y)
		{
			for (uint32_t x = 0; x < image.GetWidth(); ++x)
			{
				const glm::vec4 pixel = image.GetPixel(x, y);
				const float largest = std::max({ pixel.r, pixel.g, pixel.b });
				unsigned char rgbe[4] = {};
				if (largest > 1e-32f)
				{
					int exponent = 0;
					const float scale = std::frexp(largest, &exponent) * 256.0f / largest;
					rgbe[0] = static_cast<unsigned char>(pixel.r * scale);
					rgbe[1] = static_cast<unsigned char>(pixel.g * scale);
					rgbe[2] = static_cast<unsigned char>(pixel.b * scale);
					rgbe[3] = static_cast<unsigned char>(exponent + 128);
				}
				file.append(reinterpret_cast<const char*>(rgbe), 4);
			}
		}
		return file;
	}

	// The direction through (s, t) in [-1, 1]^2 of a cube face, solved from the major-axis table of the Vulkan
	// specification (face order +X, -X, +Y, -Y, +Z, -Z), so tests do not repeat the shaders' code.
	inline glm::vec3 CubeFaceDirection(uint32_t face, float s, float t)
	{
		switch (face)
		{
			case 0:
				return glm::normalize(glm::vec3(1.0f, -t, -s)); // sc = -z, tc = -y
			case 1:
				return glm::normalize(glm::vec3(-1.0f, -t, s)); // sc = +z, tc = -y
			case 2:
				return glm::normalize(glm::vec3(s, 1.0f, t)); // sc = +x, tc = +z
			case 3:
				return glm::normalize(glm::vec3(s, -1.0f, -t)); // sc = +x, tc = -z
			case 4:
				return glm::normalize(glm::vec3(s, -t, 1.0f)); // sc = +x, tc = -y
			default:
				return glm::normalize(glm::vec3(-s, -t, -1.0f)); // sc = -x, tc = -y
		}
	}
}
