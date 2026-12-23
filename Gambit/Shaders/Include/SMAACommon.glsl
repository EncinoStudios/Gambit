// What the three SMAA passes share: the constants, the samplers and the porting layer of ThirdParty/smaa/SMAA.hlsl
// (SMAA_CUSTOM_SL, because Vulkan GLSL cannot pass combined samplers to functions). Include this, then "SMAA.hlsl".
// Texture coordinates are those of Direct3D, (0, 0) the top-left corner, which the reference and its area texture
// assume and Vulkan shares.

#ifndef SMAA_COMMON_GLSL
#define SMAA_COMMON_GLSL

#include "ColorSpace.glsl"

layout(set = 0, binding = 8) uniform sampler u_LinearSampler; // clamped
layout(set = 0, binding = 9) uniform sampler u_PointSampler;  // clamped

layout(push_constant) uniform SmaaConstants
{
	vec4 Metrics; // 1 / width, 1 / height, width, height of the view
	uint Flags;
} u_Smaa;

const uint SmaaEncodeInput = 1u;   // edge detection: the input is linear and has to be encoded
const uint SmaaEncodeBlended = 2u; // blending: the output stores sRGB-encoded values that the shader must encode
const uint SmaaStoredLinear = 4u;  // blending: what is copied unblended is linear, not the output's stored values

#define SMAA_RT_METRICS u_Smaa.Metrics
#define SMAA_PRESET_HIGH
#define SMAA_CUSTOM_SL

#define float2 vec2
#define float3 vec3
#define float4 vec4
#define int2 ivec2
#define bool2 bvec2
#define bool4 bvec4
#define lerp(a, b, t) mix(a, b, t)
#define saturate(a) clamp(a, 0.0, 1.0)
#define mad(a, b, c) ((a) * (b) + (c))
#define SMAA_FLATTEN
#define SMAA_BRANCH

// The sampler of each texture by its name in the reference: the search texture is point sampled.
#define SmaaSampler_colorTex u_LinearSampler
#define SmaaSampler_edgesTex u_LinearSampler
#define SmaaSampler_areaTex u_LinearSampler
#define SmaaSampler_searchTex u_PointSampler
#define SmaaSampler_blendTex u_LinearSampler

#define SMAATexture2D(tex) texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) textureLod(sampler2D(tex, SmaaSampler_##tex), coord, 0.0)
#define SMAASampleLevelZeroPoint(tex, coord) textureLod(sampler2D(tex, u_PointSampler), coord, 0.0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) \
	textureLodOffset(sampler2D(tex, SmaaSampler_##tex), coord, 0.0, offset)
#define SMAASample(tex, coord) SMAASampleLevelZero(tex, coord)
#define SMAASampleOffset(tex, coord, offset) SMAASampleLevelZeroOffset(tex, coord, offset)
// Only the edge detection reads its input this way (the passes that would as well are not used): the values that
// edges are found in are the encoded ones.
#define SMAASamplePoint(tex, coord) SmaaSampleEncoded(tex, coord)

vec4 SmaaSampleEncoded(texture2D tex, vec2 coord)
{
	vec4 value = textureLod(sampler2D(tex, u_PointSampler), coord, 0.0);
	if ((u_Smaa.Flags & SmaaEncodeInput) != 0u)
	{
		value.rgb = LinearToSrgb(clamp(value.rgb, 0.0, 1.0));
	}
	return value;
}

#endif
