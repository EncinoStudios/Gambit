#pragma once

#include "Gambit/Math/Bounds.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Project/ProjectSettings.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

// The geometry of the shadow maps (D-059): no GPU objects, so that it can be tested on its own. Shadow maps hold
// reversed depth like the view: 1 nearest to the light, 0 farthest (and where nothing casts).

namespace Gambit
{
	inline constexpr uint32_t MaxCascades = 4;
	inline constexpr uint32_t MinShadowResolution = 1024;
	inline constexpr uint32_t MaxShadowResolution = 4096;
	inline constexpr uint32_t MinLocalShadowResolution = 256;
	inline constexpr uint32_t MaxLocalShadowResolution = 1024;
	inline constexpr uint32_t MaxShadowedLocalLights = 8;
	inline constexpr uint32_t MaxShadowSamples = 64;
	inline constexpr float MaxShadowBias = 16.0f;
	// The widest filter and blocker search of a cascade, as a share of its map's side (64 texels of 2048): every map
	// keeps a margin of this around what it covers.
	inline constexpr float ShadowFilterCap = 1.0f / 32.0f;

	// The settings with every value within its range (that of the reflected field); what is not a number counts as the
	// default. Scenes and project files can hold anything.
	[[nodiscard]] ShadowSettings BoundedShadowSettings(const ShadowSettings& settings);

	// Where the cascades end, as view depths (distances along the view direction) from `nearDepth` to `farDepth`: a
	// blend of evenly spaced (lambda 0) and logarithmic (lambda 1) splits, the "practical split scheme". The first
	// `count` entries are used; the last of them is `farDepth`.
	[[nodiscard]] std::array<float, MaxCascades>
	ComputeCascadeSplits(float nearDepth, float farDepth, uint32_t count, float lambda);

	// One cascade of the sun's shadow map.
	struct ShadowCascade
	{
		glm::mat4 WorldToShadow{ 1.0f }; // to clip space: x, y in -1..1, z 1 nearest to the sun
		float SplitNear = 0.0f;          // the view depths this cascade shades (the start includes the blend band)
		float SplitFar = 0.0f;
		float TexelSize = 0.0f;  // world units per texel
		float DepthRange = 0.0f; // world units from depth 0 to depth 1
		// The casters that can throw a shadow into the map (indices into the bounds given), as high as DepthRange
		// reaches.
		std::vector<uint32_t> Casters;
	};

	// The cascades of a view lit by a sun shining along `sunDirection` (the direction the light travels). Each covers
	// a sphere around its slice of the view frustum, so its size does not change when the camera turns, and moves in
	// whole texels, so shadow edges do not crawl when the camera moves. Its depth range reaches up to the casters
	// between it and the sun. Empty when nothing of the view is within the shadow distance.
	[[nodiscard]] std::vector<ShadowCascade> ComputeCascades(
		const glm::mat4& view, const glm::mat4& projection, const glm::vec3& sunDirection,
		const ShadowSettings& settings, std::span<const AABB> casters);

	// The maps of one point or spot light: one perspective map per face, with reversed depth near / distance (no
	// far plane).
	struct LocalShadowFace
	{
		glm::mat4 WorldToShadow{ 1.0f };
		std::vector<uint32_t> Casters; // indices of the casters in this face and within the light's range
		// No caster of the map is nearer than this along the face's axis, but for those whose bounds hold the light (a
		// room, a lamp's shade): bounds say nothing about those. The largest float when no other is left.
		float NearestCaster = 0.0f;
		// The directions of its corners, one unit along the axis, with room for the filters of places near its edges.
		std::array<glm::vec3, 4> Corners{};
	};

	struct LocalShadow
	{
		std::vector<LocalShadowFace> Faces; // one for a spot light; +X, -X, +Y, -Y, +Z, -Z for a point light
		float Near = 0.0f;
		float TexelPerDistance = 0.0f; // the side of a texel per unit of distance along a face's axis
	};

	// `outerAngle` is the cone's half angle in radians; `range` 0 means no limit.
	[[nodiscard]] LocalShadow ComputeSpotShadow(
		const glm::vec3& position, const glm::vec3& direction, float outerAngle, float range, uint32_t resolution,
		std::span<const AABB> casters);
	[[nodiscard]] LocalShadow
	ComputePointShadow(const glm::vec3& position, float range, uint32_t resolution, std::span<const AABB> casters);

	// Whether the map can shade anything within the view: false only when all that it covers, up to the light's range,
	// lies outside one plane of the view.
	[[nodiscard]] bool
	LightsView(const LocalShadowFace& face, const glm::vec3& position, float range, const Frustum& view) noexcept;

	// How much of a point or spot light's shadow shows (0..1) when the budget has no room for a light that matters
	// `leftOut` (0: every light has room) while this one matters `score`. Shadows fade out as the two draw level, so
	// that none appears or vanishes at once when lights trade places; lights that tie for the last place show none.
	[[nodiscard]] float LocalShadowStrength(float score, float leftOut) noexcept;
}
