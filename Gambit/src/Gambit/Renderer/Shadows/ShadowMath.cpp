#include "gbpch.h"

#include "Gambit/Renderer/Shadows/ShadowMath.h"

#include "Gambit/Renderer/Internal/Bounded.h"

namespace Gambit
{
	namespace
	{
		// The view-space position of a point of the frustum's edge through (ndcX, ndcY) at this view depth.
		glm::vec3 FrustumPoint(const glm::mat4& viewFromClip, float ndcX, float ndcY, float depth)
		{
			// Two points of the ray: on the near plane (reversed depth: 1) and behind it.
			const glm::vec4 a = viewFromClip * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
			const glm::vec4 b = viewFromClip * glm::vec4(ndcX, ndcY, 0.5f, 1.0f);
			const glm::vec3 nearPoint = glm::vec3(a) / a.w;
			const glm::vec3 farPoint = glm::vec3(b) / b.w;
			const float t = (-depth - nearPoint.z) / (farPoint.z - nearPoint.z);
			return nearPoint + (farPoint - nearPoint) * t;
		}

		// The nearest distance a local light's map holds: casters closer to the light than this are clipped away. Depth
		// near / distance in floats is equally precise at every distance, however small this is.
		constexpr float LocalNear = 0.001f;

		LocalShadowFace MakeFace(
			const glm::vec3& position, const glm::vec3& forward, float tangent, float nearDistance, float range,
			std::span<const AABB> casters)
		{
			const glm::vec3 up =
				std::abs(forward.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
			const glm::mat4 view = glm::lookAtRH(position, position + forward, up);
			// Columns: x and y over the half width, depth = near / distance (w is the distance along the axis).
			glm::mat4 projection(0.0f);
			projection[0][0] = 1.0f / tangent;
			projection[1][1] = 1.0f / tangent;
			projection[2][3] = -1.0f;
			projection[3][2] = nearDistance;
			LocalShadowFace face;
			face.WorldToShadow = projection * view;
			// A filter reaches at most an eighth of the map's width per distance to the side, a little more at an
			// angle.
			const float spread = 1.25f * tangent;
			const glm::mat3 worldFromFace = glm::transpose(glm::mat3(view));
			face.Corners = { worldFromFace * glm::vec3(-spread, -spread, -1.0f),
				             worldFromFace * glm::vec3(spread, -spread, -1.0f),
				             worldFromFace * glm::vec3(-spread, spread, -1.0f),
				             worldFromFace * glm::vec3(spread, spread, -1.0f) };
			const Frustum frustum = Frustum::FromViewProjection(face.WorldToShadow);
			// The longest a ray of the map is per unit of distance along the axis: to its corners.
			const float cornerLength = std::sqrt(1.0f + 2.0f * tangent * tangent);
			float nearest = std::numeric_limits<float>::max();
			for (uint32_t caster = 0; caster < casters.size(); ++caster)
			{
				const AABB& box = casters[caster];
				const float distance = glm::distance(position, glm::clamp(position, box.Min, box.Max));
				if (frustum.Intersects(box) && (range <= 0.0f || distance <= range))
				{
					face.Casters.push_back(caster);
					if (distance > 0.0f)
					{
						nearest = std::min(nearest, distance / cornerLength);
					}
				}
			}
			face.NearestCaster = std::max(nearest, nearDistance);
			return face;
		}

		// The square column above a cascade's map: |x - Center.x| and |y - Center.y| at most HalfExtent in the sun's
		// frame.
		struct ShadowColumn
		{
			glm::dvec3 AxisX;
			glm::dvec3 AxisY;
			glm::dvec3 TowardsSun;
			glm::dvec2 Center;
			double HalfExtent = 0.0;
		};

		// How far towards the sun the part of the box within the column reaches; nothing when the box misses it. A
		// ground of kilometres reaches far above a view of metres, but not over it: with the whole box, D16 maps would
		// lose their precision and the blocker search its aim. (In doubles, for the same ground.)
		std::optional<double> TopWithin(const AABB& box, const ShadowColumn& column)
		{
			const glm::dvec3 center = 0.5 * (glm::dvec3(box.Min) + glm::dvec3(box.Max));
			const glm::dvec3 half = 0.5 * (glm::dvec3(box.Max) - glm::dvec3(box.Min));
			// The box in the sun's frame: x and y from the column's axis, z the height.
			const auto toColumn = [&](const glm::dvec3& vector) {
				return glm::dvec3(
					glm::dot(vector, column.AxisX), glm::dot(vector, column.AxisY),
					glm::dot(vector, column.TowardsSun));
			};
			const glm::dvec3 middle = toColumn(center) - glm::dvec3(column.Center, 0.0);
			const std::array<glm::dvec3, 3> edges = { toColumn({ half.x, 0.0, 0.0 }), toColumn({ 0.0, half.y, 0.0 }),
				                                      toColumn({ 0.0, 0.0, half.z }) };
			const glm::dvec3 reach = glm::abs(edges[0]) + glm::abs(edges[1]) + glm::abs(edges[2]);
			if (!(std::abs(middle.x) <= column.HalfExtent + reach.x
			      && std::abs(middle.y) <= column.HalfExtent + reach.y))
			{
				return std::nullopt;
			}
			if (std::abs(middle.x) + reach.x <= column.HalfExtent && std::abs(middle.y) + reach.y <= column.HalfExtent)
			{
				return middle.z + reach.z;
			}
			// The highest point lies on a face of the box, within the column: each face clipped by the column's sides.
			std::optional<double> top;
			std::vector<glm::dvec3> polygon;
			std::vector<glm::dvec3> clipped;
			for (size_t axis = 0; axis < 3; ++axis)
			{
				const glm::dvec3& u = edges[(axis + 1) % 3];
				const glm::dvec3& v = edges[(axis + 2) % 3];
				for (const double side : { -1.0, 1.0 })
				{
					const glm::dvec3 face = middle + side * edges[axis];
					polygon = { face - u - v, face + u - v, face + u + v, face - u + v };
					for (const glm::dvec2& outward :
					     { glm::dvec2(1.0, 0.0), glm::dvec2(-1.0, 0.0), glm::dvec2(0.0, 1.0), glm::dvec2(0.0, -1.0) })
					{
						clipped.clear();
						for (size_t i = 0; i < polygon.size(); ++i)
						{
							const glm::dvec3& a = polygon[i];
							const glm::dvec3& b = polygon[(i + 1) % polygon.size()];
							const double outsideA = glm::dot(glm::dvec2(a), outward) - column.HalfExtent;
							const double outsideB = glm::dot(glm::dvec2(b), outward) - column.HalfExtent;
							if (outsideA <= 0.0)
							{
								clipped.push_back(a);
							}
							if ((outsideA <= 0.0) != (outsideB <= 0.0))
							{
								clipped.push_back(a + (b - a) * (outsideA / (outsideA - outsideB)));
							}
						}
						std::swap(polygon, clipped);
					}
					for (const glm::dvec3& corner : polygon)
					{
						top = std::max(top.value_or(corner.z), corner.z);
					}
				}
			}
			return top;
		}

		// A sphere around the frustum between two view depths, centred on the frustum's axis where its near and far
		// corners are equally far away.
		void
		SliceSphere(const glm::mat4& viewFromClip, float nearDepth, float farDepth, glm::vec3& center, float& radius)
		{
			std::array<glm::vec3, 8> corners{};
			for (int i = 0; i < 4; ++i)
			{
				const float x = (i & 1) != 0 ? 1.0f : -1.0f;
				const float y = (i & 2) != 0 ? 1.0f : -1.0f;
				corners[static_cast<size_t>(i)] = FrustumPoint(viewFromClip, x, y, nearDepth);
				corners[static_cast<size_t>(i) + 4] = FrustumPoint(viewFromClip, x, y, farDepth);
			}
			glm::vec2 nearAxis(0.0f);
			glm::vec2 farAxis(0.0f);
			for (size_t i = 0; i < 4; ++i)
			{
				nearAxis += glm::vec2(corners[i]) * 0.25f;
				farAxis += glm::vec2(corners[i + 4]) * 0.25f;
			}
			const glm::vec2 nearHalf = glm::vec2(corners[0]) - nearAxis;
			const glm::vec2 farHalf = glm::vec2(corners[4]) - farAxis;
			const float length = std::max(farDepth - nearDepth, 1e-4f);
			float depth = (glm::dot(farHalf, farHalf) - glm::dot(nearHalf, nearHalf) + farDepth * farDepth
			               - nearDepth * nearDepth)
				/ (2.0f * length);
			depth = std::clamp(depth, nearDepth, farDepth);
			center = glm::vec3(glm::mix(nearAxis, farAxis, (depth - nearDepth) / length), -depth);
			radius = 0.0f;
			for (const glm::vec3& corner : corners)
			{
				radius = std::max(radius, glm::length(corner - center));
			}
		}
	}

	ShadowSettings BoundedShadowSettings(const ShadowSettings& settings)
	{
		const ShadowSettings defaults;
		ShadowSettings bounded = settings;
		bounded.CascadeCount = std::clamp(settings.CascadeCount, 1u, MaxCascades);
		bounded.SplitLambda = Bounded(settings.SplitLambda, 0.0f, 1.0f, defaults.SplitLambda);
		bounded.Distance = Bounded(settings.Distance, 1.0f, 10000.0f, defaults.Distance);
		bounded.DistanceFade = Bounded(settings.DistanceFade, 0.0f, 1.0f, defaults.DistanceFade);
		bounded.CascadeBlend = Bounded(settings.CascadeBlend, 0.0f, 0.5f, defaults.CascadeBlend);
		bounded.Resolution = std::clamp(settings.Resolution, MinShadowResolution, MaxShadowResolution);
		if (settings.DepthFormat != ShadowDepthFormat::D16)
		{
			bounded.DepthFormat = ShadowDepthFormat::D32;
		}
		bounded.ConstantBias = Bounded(settings.ConstantBias, 0.0f, MaxShadowBias, defaults.ConstantBias);
		bounded.SlopeBias = Bounded(settings.SlopeBias, 0.0f, MaxShadowBias, defaults.SlopeBias);
		bounded.NormalBias = Bounded(settings.NormalBias, 0.0f, MaxShadowBias, defaults.NormalBias);
		bounded.FilterSamples = std::clamp(settings.FilterSamples, 1u, MaxShadowSamples);
		bounded.BlockerSamples = std::clamp(settings.BlockerSamples, 1u, MaxShadowSamples);
		bounded.LocalResolution =
			std::clamp(settings.LocalResolution, MinLocalShadowResolution, MaxLocalShadowResolution);
		bounded.MaxLocalLights = std::min(settings.MaxLocalLights, MaxShadowedLocalLights);
		return bounded;
	}

	std::array<float, MaxCascades> ComputeCascadeSplits(float nearDepth, float farDepth, uint32_t count, float lambda)
	{
		std::array<float, MaxCascades> splits{};
		count = std::clamp(count, 1u, MaxCascades);
		// The logarithm needs a positive near depth; an orthographic view may start at or behind the eye.
		const float logNear = std::max(nearDepth, 0.01f);
		const float logFar = std::max(farDepth, logNear);
		for (uint32_t i = 1; i <= count; ++i)
		{
			const float t = static_cast<float>(i) / static_cast<float>(count);
			const float even = nearDepth + (farDepth - nearDepth) * t;
			const float logarithmic = logNear * std::pow(logFar / logNear, t);
			splits[i - 1] = glm::mix(even, logarithmic, lambda);
		}
		splits[count - 1] = farDepth;
		return splits;
	}

	std::vector<ShadowCascade> ComputeCascades(
		const glm::mat4& view, const glm::mat4& projection, const glm::vec3& sunDirection,
		const ShadowSettings& settings, std::span<const AABB> casters)
	{
		const ShadowSettings bounded = BoundedShadowSettings(settings);
		const glm::mat4 viewFromClip = glm::inverse(projection);
		const glm::mat4 worldFromView = glm::inverse(view);
		// Reversed depth: the near plane is at 1, the far plane at 0 (at infinity its w vanishes).
		const glm::vec4 nearPlane = viewFromClip * glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
		const glm::vec4 farPlane = viewFromClip * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
		const float nearDepth = -nearPlane.z / nearPlane.w;
		float farDepth = nearDepth + bounded.Distance;
		if (std::abs(farPlane.w) > 1e-9f)
		{
			farDepth = std::min(-farPlane.z / farPlane.w, farDepth);
		}
		const float length = glm::length(sunDirection);
		if (!std::isfinite(nearDepth) || !std::isfinite(farDepth) || !(farDepth > nearDepth) || !(length > 0.0f))
		{
			return {};
		}

		// The sun's frame: x and y span the map, `towardsSun` is the height above it.
		const glm::vec3 forward = sunDirection / length;
		const glm::vec3 up = std::abs(forward.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
		const glm::vec3 axisX = glm::normalize(glm::cross(forward, up));
		const glm::vec3 axisY = glm::cross(axisX, forward);
		const glm::vec3 towardsSun = -forward;

		const std::array<float, MaxCascades> splits =
			ComputeCascadeSplits(nearDepth, farDepth, bounded.CascadeCount, bounded.SplitLambda);
		std::vector<ShadowCascade> cascades(bounded.CascadeCount);
		float previousSplit = nearDepth;
		float blendStart = nearDepth;
		for (uint32_t index = 0; index < bounded.CascadeCount; ++index)
		{
			ShadowCascade& cascade = cascades[index];
			cascade.SplitNear = blendStart;
			cascade.SplitFar = splits[index];
			// The next cascade takes over gradually over the end of this one, so it has to cover that band too.
			blendStart = cascade.SplitFar - (cascade.SplitFar - previousSplit) * bounded.CascadeBlend;
			previousSplit = cascade.SplitFar;

			glm::vec3 viewCenter;
			float radius = 0.0f;
			SliceSphere(viewFromClip, cascade.SplitNear, cascade.SplitFar, viewCenter, radius);
			// Rounded up, so that the last bits of the arithmetic cannot change the texel size from frame to frame.
			radius = std::ceil(radius * 16.0f) / 16.0f;
			const auto resolution = static_cast<float>(bounded.Resolution);
			const float margin = resolution * ShadowFilterCap + 1.0f;
			const float halfExtent = radius * resolution / (resolution - 2.0f * margin);
			cascade.TexelSize = 2.0f * halfExtent / resolution;

			const glm::vec3 center = glm::vec3(worldFromView * glm::vec4(viewCenter, 1.0f));
			// The centre moves in whole texels (in doubles: a camera far from the origin must still snap exactly).
			const auto snap = [&](const glm::vec3& axis) {
				const double along = glm::dot(glm::dvec3(center), glm::dvec3(axis));
				const double texel = cascade.TexelSize;
				return static_cast<float>(std::floor(along / texel) * texel);
			};
			const float centerX = snap(axisX);
			const float centerY = snap(axisY);
			const float centerHeight = glm::dot(center, towardsSun);
			const float low = centerHeight - radius;
			float high = centerHeight + radius;
			const ShadowColumn column{ axisX, axisY, towardsSun, { centerX, centerY }, halfExtent };
			for (uint32_t caster = 0; caster < casters.size(); ++caster)
			{
				const std::optional<double> top = TopWithin(casters[caster], column);
				if (top && *top >= low)
				{
					cascade.Casters.push_back(caster);
					// A texel to spare: rounding must not push a caster out of the map's depths.
					high = std::max(high, static_cast<float>(*top) + cascade.TexelSize);
				}
			}
			cascade.DepthRange = high - low;

			// Rows of an orthographic projection: x, y to -1..1 across the map, depth 0..1 from `low` to `high`.
			const float scale = 1.0f / halfExtent;
			const float depthScale = 1.0f / cascade.DepthRange;
			cascade.WorldToShadow = glm::transpose(glm::mat4(
				glm::vec4(axisX * scale, -centerX * scale), glm::vec4(axisY * scale, -centerY * scale),
				glm::vec4(towardsSun * depthScale, -low * depthScale), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)));
		}
		return cascades;
	}

	LocalShadow ComputeSpotShadow(
		const glm::vec3& position, const glm::vec3& direction, float outerAngle, float range, uint32_t resolution,
		std::span<const AABB> casters)
	{
		const float length = glm::length(direction);
		if (!(length > 0.0f) || !std::isfinite(outerAngle) || resolution == 0)
		{
			return {};
		}
		LocalShadow shadow;
		shadow.Near = LocalNear;
		// Two texels beyond the cone on every side, for the bilinear comparison at its edge.
		const float widen = 1.0f + 4.0f / static_cast<float>(resolution);
		const float tangent = std::max(std::tan(std::clamp(outerAngle, 0.0f, glm::radians(89.0f))), 0.01f) * widen;
		shadow.TexelPerDistance = 2.0f * tangent / static_cast<float>(resolution);
		shadow.Faces.push_back(MakeFace(position, direction / length, tangent, shadow.Near, range, casters));
		return shadow;
	}

	LocalShadow
	ComputePointShadow(const glm::vec3& position, float range, uint32_t resolution, std::span<const AABB> casters)
	{
		if (resolution == 0)
		{
			return {};
		}
		LocalShadow shadow;
		shadow.Near = LocalNear;
		const float tangent = 1.0f + 4.0f / static_cast<float>(resolution);
		shadow.TexelPerDistance = 2.0f * tangent / static_cast<float>(resolution);
		for (const glm::vec3& axis : { glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0),
		                               glm::vec3(0, 0, 1), glm::vec3(0, 0, -1) })
		{
			shadow.Faces.push_back(MakeFace(position, axis, tangent, shadow.Near, range, casters));
		}
		return shadow;
	}

	bool LightsView(const LocalShadowFace& face, const glm::vec3& position, float range, const Frustum& view) noexcept
	{
		// The pyramid from the light to its range, or without end.
		return std::ranges::none_of(view.Planes, [&](const glm::vec4& plane) {
			const float light = glm::dot(glm::vec3(plane), position) + plane.w;
			return light < 0.0f && std::ranges::all_of(face.Corners, [&](const glm::vec3& corner) {
					   const float slope = glm::dot(glm::vec3(plane), corner);
					   return range > 0.0f ? light + slope * range < 0.0f : slope <= 0.0f;
				   });
		});
	}

	float LocalShadowStrength(float score, float leftOut) noexcept
	{
		// Full from this much more brightness at the camera on: a tenth of the distance.
		constexpr float FullLead = 0.2f;
		return leftOut > 0.0f ? std::clamp((score / leftOut - 1.0f) / FullLead, 0.0f, 1.0f) : 1.0f;
	}
}
