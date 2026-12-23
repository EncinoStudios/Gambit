#version 460
#extension GL_GOOGLE_include_directive : require

// SMAA 1x, first pass (D-121, D-134): the edges of the tonemapped picture by the luma of its encoded values. r marks
// an edge at the left of the pixel, g one at its top; pixels without either are discarded and keep the clear color.

#include "SMAACommon.glsl"
#include "SMAA.hlsl"

layout(set = 0, binding = 0) uniform texture2D u_Color;

layout(location = 0) in vec2 v_UV;

layout(location = 0) out vec4 o_Edges;

void main()
{
	vec4 offset[3];
	SMAAEdgeDetectionVS(v_UV, offset);
	o_Edges = vec4(SMAALumaEdgeDetectionPS(v_UV, offset, u_Color), 0.0, 0.0);
}
