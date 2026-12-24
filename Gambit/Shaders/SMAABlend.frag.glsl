#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require

// SMAA 1x, third pass: blends each pixel with its neighbors by the weights, in linear light. A pixel without weights
// is copied as tonemapping stored it, bit for bit.

#include "SMAACommon.glsl"
#include "SMAA.hlsl"

layout(set = 0, binding = 0) uniform texture2D u_Color;  // decodes to linear values
layout(set = 0, binding = 1) uniform texture2D u_Weights;
layout(set = 0, binding = 2) uniform texture2D u_Stored; // the values as the output takes them (see SmaaStoredLinear)

layout(location = 0) in vec2 v_UV;

layout(location = 0) out vec4 o_Color;

void main()
{
	vec4 offset;
	SMAANeighborhoodBlendingVS(v_UV, offset);
	// The test of SMAANeighborhoodBlendingPS for a pixel that blends with nothing.
	vec4 weights;
	weights.x = textureLod(sampler2D(u_Weights, u_LinearSampler), offset.xy, 0.0).a;
	weights.y = textureLod(sampler2D(u_Weights, u_LinearSampler), offset.zw, 0.0).g;
	weights.wz = textureLod(sampler2D(u_Weights, u_LinearSampler), v_UV, 0.0).xz;
	vec4 color = texelFetch(u_Stored, ivec2(gl_FragCoord.xy), 0);
	bool linear = (u_Smaa.Flags & SmaaStoredLinear) != 0u;
	if (dot(weights, vec4(1.0)) >= 1e-5)
	{
		color.rgb = SMAANeighborhoodBlendingPS(v_UV, offset, u_Color, u_Weights).rgb; // alpha is no color to blend
		linear = true;
	}
	if (linear && (u_Smaa.Flags & SmaaEncodeBlended) != 0u)
	{
		color.rgb = LinearToSrgb(color.rgb);
	}
	o_Color = color;
}
