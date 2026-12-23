#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require

// Ground-truth ambient occlusion (Jimenez et al. 2016, D-069): for a few slices through the view direction, the
// horizons that the depth buffer shows on both sides, and the cosine-weighted arc between them that stays open. No
// history: the noise is a function of the pixel, and AOBlur takes it out. Output: r the visibility (1 open), g the
// depth for the depth-aware filters (OcclusionDepth.glsl).

#include "Normals.glsl"
#include "OcclusionDepth.glsl"

layout(set = 0, binding = 0) uniform texture2D u_Depth;
layout(set = 0, binding = 1) uniform texture2D u_Normals;

layout(push_constant) uniform OcclusionConstants
{
	mat4 ViewFromClip;
	vec4 Params;  // x: radius (world), y: intensity, z: falloff, w: pixels per world unit (at distance 1 if x below)
	uvec4 Counts; // x: slices, y: steps per side, z: pixels of the depth per pixel of the output, w: perspective
} u_Occlusion;

layout(location = 0) out vec2 o_Occlusion;

const float Pi = 3.14159265;
// The sine of the elevation above the surface's tangent plane below which a sample does not occlude. Samples sit on
// pixel centres, up to half a pixel beside their slice, where the surface itself can look like a horizon.
const float TangentBias = 0.05;

vec3 ViewPosition(ivec2 pixel, float depth, vec2 size)
{
	vec2 uv = (vec2(pixel) + 0.5) / size;
	vec4 position = u_Occlusion.ViewFromClip * vec4(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y, depth, 1.0);
	return position.xyz / position.w;
}

float InterleavedGradientNoise(vec2 pixel)
{
	return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

void main()
{
	ivec2 size = textureSize(u_Depth, 0);
	int scale = int(u_Occlusion.Counts.z);
	ivec2 center = min(ivec2(gl_FragCoord.xy) * scale, size - 1);
	float depth = texelFetch(u_Depth, center, 0).r;
	if (depth <= 0.0)
	{
		o_Occlusion = vec2(1.0, 0.0);
		return;
	}
	vec3 position = ViewPosition(center, depth, vec2(size));
	vec3 normal = DecodeNormal(texelFetch(u_Normals, center, 0).rg);
	bool perspective = u_Occlusion.Counts.w != 0u;
	vec3 toEye = perspective ? -normalize(position) : vec3(0.0, 0.0, 1.0);

	float radius = u_Occlusion.Params.x;
	float fadeStart = radius * u_Occlusion.Params.z;
	// No less near the camera, where it covers much of the screen: the same corner is as dark from anywhere.
	float radiusPixels =
		min(radius * u_Occlusion.Params.w / (perspective ? max(-position.z, 1e-4) : 1.0), float(size.x + size.y));

	uint slices = u_Occlusion.Counts.x;
	uint steps = u_Occlusion.Counts.y;
	float sliceNoise = InterleavedGradientNoise(gl_FragCoord.xy);
	float stepNoise = InterleavedGradientNoise(gl_FragCoord.yx + vec2(17.0, 43.0));

	float visibility = 0.0;
	float open = 0.0; // what an unoccluded surface would add up to
	for (uint slice = 0u; slice < slices; ++slice)
	{
		float phi = (float(slice) + sliceNoise) / float(slices) * Pi;
		vec3 direction = vec3(cos(phi), sin(phi), 0.0);
		vec3 across = direction - toEye * dot(direction, toEye);
		vec3 axis = normalize(cross(direction, toEye));
		vec3 inPlane = normal - axis * dot(normal, axis);
		float projected = length(inPlane);
		if (projected < 1e-4)
		{
			continue;
		}
		float cosNormal = clamp(dot(inPlane, toEye) / projected, -1.0, 1.0);
		float gamma = sign(dot(across, inPlane)) * acos(cosNormal);

		// The horizons start at the surface's own plane.
		float horizon[2] = float[](cos(gamma + 0.5 * Pi), cos(gamma - 0.5 * Pi));
		for (int side = 0; side < 2; ++side)
		{
			vec2 toward = (side == 0 ? 1.0 : -1.0) * vec2(direction.x, -direction.y);
			float lowest = horizon[side];
			for (uint i = 0u; i < steps; ++i)
			{
				// Denser near the pixel, where occluders matter most, and never the pixel itself.
				float t = (float(i) + stepNoise) / float(steps);
				float offset = max(t * t * radiusPixels, float(i) + 1.0);
				ivec2 pixel = ivec2(floor(vec2(center) + 0.5 + toward * offset));
				if (any(lessThan(pixel, ivec2(0))) || any(greaterThanEqual(pixel, size)))
				{
					break;
				}
				float there = texelFetch(u_Depth, pixel, 0).r;
				if (there <= 0.0)
				{
					continue;
				}
				vec3 delta = ViewPosition(pixel, there, vec2(size)) - position;
				float away = length(delta);
				if (away >= radius || away < 1e-6)
				{
					continue;
				}
				float weight = away <= radius - fadeStart ? 1.0 : (radius - away) / max(fadeStart, 1e-6);
				weight *= clamp(dot(delta, normal) / away / TangentBias - 1.0, 0.0, 1.0);
				horizon[side] = max(horizon[side], mix(lowest, dot(delta, toEye) / away, weight));
			}
		}
		float h0 = -acos(clamp(horizon[1], -1.0, 1.0));
		float h1 = acos(clamp(horizon[0], -1.0, 1.0));
		float sine = sin(gamma);
		float arc0 = (cosNormal + 2.0 * h0 * sine - cos(2.0 * h0 - gamma)) * 0.25;
		float arc1 = (cosNormal + 2.0 * h1 * sine - cos(2.0 * h1 - gamma)) * 0.25;
		visibility += projected * (arc0 + arc1);
		open += projected * (cosNormal + gamma * sine);
	}
	float result = open > 1e-4 ? clamp(visibility / open, 0.0, 1.0) : 1.0;
	o_Occlusion = vec2(
		pow(result, u_Occlusion.Params.y), OcclusionDepth(u_Occlusion.ViewFromClip, position.z));
}
