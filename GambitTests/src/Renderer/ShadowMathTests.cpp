#include <doctest/doctest.h>

#include "Gambit/Renderer/Components/RenderComponents.h"
#include "Gambit/Renderer/RenderView.h"
#include "Gambit/Renderer/Shadows/ShadowMath.h"

#include <array>
#include <cmath>
#include <limits>
#include <vector>

using namespace Gambit;

namespace
{
	glm::mat4 LookAt(const glm::vec3& eye, const glm::vec3& target)
	{
		return glm::lookAtRH(eye, target, glm::vec3(0.0f, 1.0f, 0.0f));
	}

	glm::mat4 Projection(float farPlane = 500.0f)
	{
		CameraComponent camera;
		camera.Near = 0.5f;
		camera.Far = farPlane;
		return MakeProjection(camera, 16.0f / 9.0f);
	}

	// A point's position in a cascade map, in texels.
	glm::vec2 Texels(const ShadowCascade& cascade, const glm::vec3& world, float resolution)
	{
		const glm::vec4 clip = cascade.WorldToShadow * glm::vec4(world, 1.0f);
		return (glm::vec2(clip) * 0.5f + 0.5f) * resolution;
	}
}

TEST_CASE("Renderer: cascade splits blend even and logarithmic spacing")
{
	const std::array<float, MaxCascades> even = ComputeCascadeSplits(1.0f, 81.0f, 4, 0.0f);
	CHECK(even == std::array<float, MaxCascades>{ 21.0f, 41.0f, 61.0f, 81.0f });
	const std::array<float, MaxCascades> logarithmic = ComputeCascadeSplits(1.0f, 81.0f, 4, 1.0f);
	CHECK(logarithmic[0] == doctest::Approx(3.0f));
	CHECK(logarithmic[1] == doctest::Approx(9.0f));
	CHECK(logarithmic[2] == doctest::Approx(27.0f));
	CHECK(logarithmic[3] == 81.0f);
	const std::array<float, MaxCascades> half = ComputeCascadeSplits(1.0f, 81.0f, 4, 0.5f);
	CHECK(half[0] == doctest::Approx(12.0f));
	CHECK(half[2] == doctest::Approx(44.0f));
	const std::array<float, MaxCascades> two = ComputeCascadeSplits(1.0f, 81.0f, 2, 1.0f);
	CHECK(two[0] == doctest::Approx(9.0f));
	CHECK(two[1] == 81.0f);
	// A near plane at or behind the eye (orthographic views) still gives increasing splits.
	const std::array<float, MaxCascades> behind = ComputeCascadeSplits(-5.0f, 40.0f, 4, 0.75f);
	CHECK(behind[0] > -5.0f);
	CHECK(behind[1] > behind[0]);
	CHECK(behind[3] == 40.0f);
}

TEST_CASE("Renderer: cascades cover their slice of the view and only move in whole texels")
{
	ShadowSettings settings;
	settings.Resolution = 2048;
	settings.Distance = 80.0f;
	const glm::vec3 sun = glm::normalize(glm::vec3(-0.4f, -1.0f, -0.3f));
	const glm::vec3 eye(31.7f, 4.2f, -57.3f);
	const glm::vec3 ahead = glm::normalize(glm::vec3(0.3f, -0.2f, -1.0f));
	const glm::mat4 view = LookAt(eye, eye + ahead);
	const std::vector<ShadowCascade> cascades = ComputeCascades(view, Projection(), sun, settings, {});
	REQUIRE(cascades.size() == 4);
	CHECK(cascades.front().SplitNear == doctest::Approx(0.5f));
	CHECK(cascades.back().SplitFar == doctest::Approx(80.5f));
	const glm::mat4 worldFromClip = glm::inverse(Projection() * view);
	for (size_t i = 0; i < cascades.size(); ++i)
	{
		const ShadowCascade& cascade = cascades[i];
		CAPTURE(i);
		if (i > 0)
		{
			// The blend band of the previous cascade is covered too.
			const float length = cascades[i - 1].SplitFar - (i > 1 ? cascades[i - 2].SplitFar : 0.5f);
			CHECK(cascade.SplitNear == doctest::Approx(cascades[i - 1].SplitFar - 0.1f * length));
			CHECK(cascade.TexelSize > cascades[i - 1].TexelSize);
		}
		// Every corner of the slice is inside the map, with a margin for the filter.
		const float margin = 2048.0f * ShadowFilterCap;
		for (const float depth : { cascade.SplitNear, cascade.SplitFar })
		{
			for (const glm::vec2 corner : { glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(-1, 1), glm::vec2(1, 1) })
			{
				const glm::vec4 clip = Projection() * glm::vec4(0.0f, 0.0f, -depth, 1.0f);
				glm::vec4 world = worldFromClip * glm::vec4(corner, clip.z / clip.w, 1.0f);
				world /= world.w;
				const glm::vec2 at = Texels(cascade, glm::vec3(world), 2048.0f);
				CHECK(at.x >= margin);
				CHECK(at.x <= 2048.0f - margin);
				CHECK(at.y >= margin);
				CHECK(at.y <= 2048.0f - margin);
				const float z = (cascade.WorldToShadow * world).z;
				CHECK(z >= -1e-3f);
				CHECK(z <= 1.0f + 1e-3f);
			}
		}
	}

	// Moving the camera by less than a texel, or turning it, keeps every world point at the same place within its
	// texel, so shadow edges do not crawl. The size of the texels does not change either.
	const glm::vec3 point(30.0f, 1.0f, -70.0f);
	const std::array moved = {
		LookAt(eye + glm::vec3(0.37f, 0.11f, -0.23f) * cascades[0].TexelSize, eye + ahead),
		LookAt(eye + glm::vec3(5.3f, 0.4f, -2.9f), eye + glm::vec3(5.3f, 0.4f, -2.9f) + ahead),
		LookAt(eye, eye + glm::normalize(glm::vec3(1.0f, -0.1f, 0.4f))),
	};
	for (const glm::mat4& other : moved)
	{
		const std::vector<ShadowCascade> after = ComputeCascades(other, Projection(), sun, settings, {});
		REQUIRE(after.size() == 4);
		for (size_t i = 0; i < 4; ++i)
		{
			CAPTURE(i);
			CHECK(after[i].TexelSize == cascades[i].TexelSize);
			const glm::vec2 shift = Texels(after[i], point, 2048.0f) - Texels(cascades[i], point, 2048.0f);
			CHECK(std::abs(shift.x - std::round(shift.x)) < 0.02f);
			CHECK(std::abs(shift.y - std::round(shift.y)) < 0.02f);
		}
	}
}

TEST_CASE("Renderer: cascades take the casters that can shade them and reach up to them")
{
	ShadowSettings settings;
	settings.CascadeCount = 1;
	settings.Distance = 20.0f;
	const glm::vec3 sun(0.0f, -1.0f, 0.0f);
	const glm::mat4 view = LookAt(glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.0f, 5.0f, -10.0f));
	const auto box = [](const glm::vec3& center) { return AABB{ center - glm::vec3(1.0f), center + glm::vec3(1.0f) }; };
	const std::vector<AABB> casters = {
		box({ 0.0f, 0.0f, -10.0f }),   // in the view
		box({ 0.0f, 500.0f, -10.0f }), // far above it: it shades it all the same
		box({ 500.0f, 0.0f, -10.0f }), // beside it
		box({ 0.0f, -500.0f, -10.0f }) // below everything the view shows
	};
	const std::vector<ShadowCascade> cascades = ComputeCascades(view, Projection(), sun, settings, casters);
	REQUIRE(cascades.size() == 1);
	CHECK(cascades[0].Casters == std::vector<uint32_t>{ 0, 1 });
	const float above = (cascades[0].WorldToShadow * glm::vec4(0.0f, 501.0f, -10.0f, 1.0f)).z;
	CHECK(above == doctest::Approx(1.0f).epsilon(0.001)); // a texel to spare
	CHECK(cascades[0].DepthRange > 500.0f);
}

TEST_CASE("Renderer: a ground far larger than the view does not stretch the cascades' depths")
{
	ShadowSettings settings;
	settings.CascadeCount = 1;
	settings.Distance = 20.0f;
	const glm::vec3 sun = glm::normalize(glm::vec3(1.0f, -1.0f, 0.0f));
	const glm::mat4 view = LookAt(glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.0f, 5.0f, -10.0f));
	// 200 km across: its far end reaches 70 km further towards the slanted sun than the part below the view.
	const AABB ground{ glm::vec3(-1e5f, -0.5f, -1e5f), glm::vec3(1e5f, 0.0f, 1e5f) };
	const std::vector<ShadowCascade> alone = ComputeCascades(view, Projection(), sun, settings, {});
	const std::vector<ShadowCascade> on = ComputeCascades(view, Projection(), sun, settings, std::array{ ground });
	REQUIRE(alone.size() == 1);
	REQUIRE(on.size() == 1);
	CHECK(on[0].Casters == std::vector<uint32_t>{ 0 });
	CHECK(on[0].DepthRange < 2.0f * alone[0].DepthRange);
	// A caster that crosses the map's edge counts with its part above the map: a bar rising to the left, of which
	// only the end reaches over the view, is as high as that end.
	const AABB bar{ glm::vec3(-1000.0f, 90.0f, -11.0f), glm::vec3(-95.0f, 91.0f, -9.0f) };
	const std::vector<ShadowCascade> under = ComputeCascades(view, Projection(), sun, settings, std::array{ bar });
	REQUIRE(under[0].Casters.size() == 1);
	const float top = (under[0].WorldToShadow * glm::vec4(-95.0f, 91.0f, -10.0f, 1.0f)).z;
	CHECK(top > 0.5f);
	CHECK(top < 1.0f);
}

TEST_CASE("Renderer: shadow settings are kept within their ranges")
{
	ShadowSettings wild;
	wild.CascadeCount = 100;
	wild.SplitLambda = std::numeric_limits<float>::quiet_NaN();
	wild.Distance = std::numeric_limits<float>::infinity();
	wild.DistanceFade = -3.0f;
	wild.CascadeBlend = 9.0f;
	wild.Resolution = 100000;
	wild.DepthFormat = static_cast<ShadowDepthFormat>(77);
	wild.ConstantBias = -1.0f;
	wild.SlopeBias = 1e9f;
	wild.FilterSamples = 0;
	wild.BlockerSamples = 1000;
	wild.LocalResolution = 1;
	wild.MaxLocalLights = 1000;
	const ShadowSettings bounded = BoundedShadowSettings(wild);
	CHECK(bounded.CascadeCount == 4);
	CHECK(bounded.SplitLambda == ShadowSettings{}.SplitLambda);
	CHECK(bounded.Distance == ShadowSettings{}.Distance);
	CHECK(bounded.DistanceFade == 0.0f);
	CHECK(bounded.CascadeBlend == 0.5f);
	CHECK(bounded.Resolution == 4096);
	CHECK(bounded.DepthFormat == ShadowDepthFormat::D32);
	CHECK(bounded.ConstantBias == 0.0f);
	CHECK(bounded.SlopeBias == 16.0f);
	CHECK(bounded.FilterSamples == 1);
	CHECK(bounded.BlockerSamples == 64);
	CHECK(bounded.LocalResolution == 256);
	CHECK(bounded.MaxLocalLights == 8);
	CHECK(ComputeCascades(glm::mat4(1.0f), Projection(), glm::vec3(0.0f), wild, {}).empty());
}

TEST_CASE("Renderer: the six maps of a point light cover every direction and take the casters they see")
{
	const glm::vec3 light(1.0f, 2.0f, 3.0f);
	const auto box = [](const glm::vec3& center) { return AABB{ center - glm::vec3(0.1f), center + glm::vec3(0.1f) }; };
	const std::array<glm::vec3, 6> axes = { glm::vec3(1, 0, 0),  glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0),
		                                    glm::vec3(0, -1, 0), glm::vec3(0, 0, 1),  glm::vec3(0, 0, -1) };
	std::vector<AABB> casters;
	for (const glm::vec3& axis : axes)
	{
		casters.push_back(box(light + axis * 3.0f));
	}
	casters.push_back(box(light + glm::vec3(20.0f, 0.0f, 0.0f))); // out of range
	const LocalShadow shadow = ComputePointShadow(light, 10.0f, 512, casters);
	REQUIRE(shadow.Faces.size() == 6);
	CHECK(shadow.Near == 0.001f);
	// 90 degrees and two texels on either side.
	CHECK(shadow.TexelPerDistance == doctest::Approx(2.0f * (1.0f + 4.0f / 512.0f) / 512.0f));
	for (uint32_t face = 0; face < 6; ++face)
	{
		CAPTURE(face);
		CHECK(shadow.Faces[face].Casters == std::vector<uint32_t>{ face });
		// A point near the corner of the face's 90 degrees: inside the map, depth near / distance along the axis.
		const glm::vec3 axis = axes[face];
		const glm::vec3 side(axis.y, axis.z, axis.x);
		const glm::vec3 other = glm::cross(axis, side);
		const glm::vec4 clip =
			shadow.Faces[face].WorldToShadow * glm::vec4(light + (axis + 0.999f * side + 0.999f * other) * 5.0f, 1.0f);
		CHECK(clip.w == doctest::Approx(5.0f));
		CHECK(std::abs(clip.x / clip.w) < 1.0f);
		CHECK(std::abs(clip.y / clip.w) < 1.0f);
		CHECK(clip.z / clip.w == doctest::Approx(0.001f / 5.0f));
		// The box starts 2.9 away along the axis; in the map's corners less of a ray's length counts along the axis.
		CHECK(shadow.Faces[face].NearestCaster <= 2.9f);
		CHECK(shadow.Faces[face].NearestCaster > 2.9f / 1.8f);
	}
	// A room around the light says nothing about how near its walls are; the box within it still counts.
	const AABB room{ light - glm::vec3(5.0f), light + glm::vec3(5.0f) };
	const LocalShadow inside = ComputePointShadow(light, 0.0f, 512, std::array{ room, casters[0] });
	CHECK(inside.Faces[0].Casters.size() == 2);
	CHECK(inside.Faces[0].NearestCaster == shadow.Faces[0].NearestCaster);
	CHECK(inside.Faces[1].Casters.size() == 1);
	CHECK(inside.Faces[1].NearestCaster == std::numeric_limits<float>::max());
}

TEST_CASE("Renderer: a local light's shadow fades as another light draws level with it")
{
	CHECK(LocalShadowStrength(1.0f, 0.0f) == 1.0f);
	CHECK(LocalShadowStrength(5.0f, 1.0f) == 1.0f);
	CHECK(LocalShadowStrength(1.0f, 1.0f) == 0.0f);
	CHECK(LocalShadowStrength(1.1f, 1.0f) == doctest::Approx(0.5f));
	CHECK(LocalShadowStrength(1.0001f, 1.0f) < 0.001f);
}

TEST_CASE("Renderer: a point light only needs the maps that can shade the view")
{
	const glm::mat4 view = LookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f));
	CameraComponent camera;
	camera.VerticalFOV = 60.0f;
	const Frustum seen = Frustum::FromViewProjection(MakeProjection(camera, 1.0f) * view);
	const auto needed = [&](const glm::vec3& light, float range) {
		std::vector<bool> faces;
		for (const LocalShadowFace& face : ComputePointShadow(light, range, 512, {}).Faces)
		{
			faces.push_back(LightsView(face, light, range, seen));
		}
		return faces; // +X, -X, +Y, -Y, +Z, -Z
	};
	// In the middle of the view, all of them.
	CHECK(needed(glm::vec3(0.0f, 0.0f, -10.0f), 5.0f) == std::vector<bool>(6, true));
	// Behind the camera, only the one that looks ahead like it: the others are wider than the view. So too without a
	// range; a short one does not reach the view at all.
	CHECK(needed(glm::vec3(0.0f, 0.0f, 2.0f), 10.0f) == std::vector<bool>{ false, false, false, false, false, true });
	CHECK(needed(glm::vec3(0.0f, 0.0f, 2.0f), 0.0f) == std::vector<bool>{ false, false, false, false, false, true });
	CHECK(needed(glm::vec3(0.0f, 0.0f, 2.0f), 1.0f) == std::vector<bool>(6, false));
	// Far to the left of the view, those that look left or straight ahead cannot shade it.
	const std::vector<bool> left = needed(glm::vec3(-40.0f, 0.0f, -10.0f), 60.0f);
	CHECK(left[0]);
	CHECK_FALSE(left[1]);
}

TEST_CASE("Renderer: a spot light's map covers its cone")
{
	const glm::vec3 light(0.0f, 5.0f, 0.0f);
	const float outer = glm::radians(30.0f);
	const std::vector<AABB> casters = { AABB{ glm::vec3(-0.1f), glm::vec3(0.1f) },
		                                AABB{ glm::vec3(10.0f), glm::vec3(11.0f) } };
	const LocalShadow shadow = ComputeSpotShadow(light, glm::vec3(0.0f, -2.0f, 0.0f), outer, 0.0f, 512, casters);
	REQUIRE(shadow.Faces.size() == 1);
	CHECK(shadow.Faces[0].Casters == std::vector<uint32_t>{ 0 });
	const float reach = 5.0f * std::tan(outer);
	for (const glm::vec3& edge : { glm::vec3(reach, 0, 0), glm::vec3(0, 0, -reach) })
	{
		const glm::vec4 clip = shadow.Faces[0].WorldToShadow * glm::vec4(edge, 1.0f);
		const glm::vec2 ndc = glm::vec2(clip) / clip.w;
		// The cone's edge lies two texels within the map.
		CHECK(glm::length(ndc) == doctest::Approx(1.0f / (1.0f + 4.0f / 512.0f)));
	}
	CHECK(ComputeSpotShadow(light, glm::vec3(0.0f), outer, 0.0f, 512, casters).Faces.empty());
}
