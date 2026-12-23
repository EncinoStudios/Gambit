#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require

// Half resolution ambient occlusion to full resolution: the four low-resolution pixels around this one, weighted by
// distance and by how close their depth is to this pixel's (joint bilateral). Pixel (x, y) of the source was
// computed at pixel (2x, 2y) of the depth.

#include "OcclusionDepth.glsl"

layout(set = 0, binding = 0) uniform texture2D u_Source; // r: visibility, g: depth (OcclusionDepth.glsl)
layout(set = 0, binding = 1) uniform texture2D u_Depth;

layout(push_constant) uniform UpsampleConstants
{
	mat4 ViewFromClip;
	float Tolerance;
	float ViewHeight;
} u_Upsample;

layout(location = 0) out vec2 o_Occlusion;

void main()
{
	ivec2 size = textureSize(u_Depth, 0);
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	float depth = texelFetch(u_Depth, pixel, 0).r;
	if (depth <= 0.0)
	{
		o_Occlusion = vec2(1.0, 0.0);
		return;
	}
	vec2 uv = gl_FragCoord.xy / vec2(size);
	vec4 position = u_Upsample.ViewFromClip * vec4(2.0 * uv.x - 1.0, 1.0 - 2.0 * uv.y, depth, 1.0);
	float here = OcclusionDepth(u_Upsample.ViewFromClip, position.z / position.w);
	float spread = OcclusionDepthSpread(here, u_Upsample.Tolerance, u_Upsample.ViewHeight);

	ivec2 low = textureSize(u_Source, 0);
	vec2 at = vec2(pixel) * 0.5;
	ivec2 base = ivec2(floor(at));
	vec2 f = at - vec2(base);
	float sum = 0.0;
	float weights = 0.0;
	float nearest = 1.0;
	float nearestOff = 1e30;
	for (int i = 0; i < 4; ++i)
	{
		ivec2 offset = ivec2(i & 1, i >> 1);
		vec2 tap = texelFetch(u_Source, min(base + offset, low - 1), 0).rg;
		float off = abs(tap.g - here) / spread;
		if (off < nearestOff)
		{
			nearestOff = off;
			nearest = tap.r;
		}
		vec2 bilinear = mix(1.0 - f, f, vec2(offset));
		float weight = bilinear.x * bilinear.y * exp(-off * off);
		sum += weight * tap.r;
		weights += weight;
	}
	// Nothing on this surface among the four (a thin edge): the closest in depth.
	o_Occlusion = vec2(weights > 1e-3 ? sum / weights : nearest, here);
}
