#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require

// One direction of the separable, depth-aware blur of the ambient occlusion: neighbours on another surface (their
// depth differs by more than the tolerance) do not take part, so edges stay.

#include "OcclusionDepth.glsl"

layout(set = 0, binding = 0) uniform texture2D u_Source; // r: visibility, g: depth (OcclusionDepth.glsl)

layout(push_constant) uniform BlurConstants
{
	ivec2 Direction;
	int Radius;
	float Tolerance;
	float ViewHeight;
} u_Blur;

layout(location = 0) out vec2 o_Occlusion;

void main()
{
	ivec2 size = textureSize(u_Source, 0);
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	vec2 center = texelFetch(u_Source, pixel, 0).rg;
	if (center.g <= 0.0)
	{
		o_Occlusion = center;
		return;
	}
	float sigma = max(0.5 * float(u_Blur.Radius), 0.5);
	float spread = OcclusionDepthSpread(center.g, u_Blur.Tolerance, u_Blur.ViewHeight);
	float sum = center.r;
	float weights = 1.0;
	for (int side = -1; side <= 1; side += 2)
	{
		// The slope of the surface, from the first neighbour: a tilted floor is one surface, not many edges.
		float slope = 0.0;
		for (int i = 1; i <= u_Blur.Radius; ++i)
		{
			ivec2 at = clamp(pixel + side * i * u_Blur.Direction, ivec2(0), size - 1);
			vec2 tap = texelFetch(u_Source, at, 0).rg;
			if (tap.g <= 0.0)
			{
				break;
			}
			if (i == 1 && abs(tap.g - center.g) < 4.0 * spread)
			{
				slope = tap.g - center.g;
			}
			float off = (tap.g - center.g - slope * float(i)) / spread;
			float weight = exp(-0.5 * float(i * i) / (sigma * sigma) - off * off);
			sum += weight * tap.r;
			weights += weight;
		}
	}
	o_Occlusion = vec2(sum / weights, center.g);
}
