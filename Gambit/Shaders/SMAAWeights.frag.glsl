#version 460
#extension GL_GOOGLE_include_directive : require

// SMAA 1x, second pass: how much each pixel next to an edge takes from the pixel across it, from the shape of the
// edge's line and the areas that the reference precomputed for every shape.

#include "SMAACommon.glsl"
#include "SMAA.hlsl"

layout(set = 0, binding = 0) uniform texture2D u_Edges;
layout(set = 0, binding = 1) uniform texture2D u_Area;
layout(set = 0, binding = 2) uniform texture2D u_Search;

layout(location = 0) in vec2 v_UV;

layout(location = 0) out vec4 o_Weights;

void main()
{
	vec2 pixel;
	vec4 offset[3];
	SMAABlendingWeightCalculationVS(v_UV, pixel, offset);
	o_Weights = SMAABlendingWeightCalculationPS(v_UV, pixel, offset, u_Edges, u_Area, u_Search, vec4(0.0));
}
