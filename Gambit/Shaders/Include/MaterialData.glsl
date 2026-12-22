#ifndef GAMBIT_MATERIAL_DATA_GLSL
#define GAMBIT_MATERIAL_DATA_GLSL

// The material of a draw: set 1 of the scene and shadow passes (RenderResources).

layout(set = 1, binding = 0) uniform MaterialConstants
{
	vec4 BaseColor;
	vec4 Emissive; // rgb: emissive color times strength
	vec4 UVTransform; // xy: tiling, zw: offset
	float Metallic;
	float Roughness;
	float NormalScale;
	float OcclusionStrength;
	float AlphaCutoff;
	uint AlphaMode; // 0 opaque, 1 mask, 2 blend
	uint Flags;     // MaterialFlag* bits
	uint MaterialPadding;
} u_Material;

layout(set = 1, binding = 1) uniform texture2D u_BaseColorTexture;
layout(set = 1, binding = 2) uniform sampler u_BaseColorSampler;
layout(set = 1, binding = 3) uniform texture2D u_MetallicRoughnessTexture;
layout(set = 1, binding = 4) uniform sampler u_MetallicRoughnessSampler;
layout(set = 1, binding = 5) uniform texture2D u_NormalTexture;
layout(set = 1, binding = 6) uniform sampler u_NormalSampler;
layout(set = 1, binding = 7) uniform texture2D u_OcclusionTexture;
layout(set = 1, binding = 8) uniform sampler u_OcclusionSampler;
layout(set = 1, binding = 9) uniform texture2D u_EmissiveTexture;
layout(set = 1, binding = 10) uniform sampler u_EmissiveSampler;

const uint AlphaModeOpaque = 0u;
const uint AlphaModeMask = 1u;
const uint AlphaModeBlend = 2u;

// The material has a normal map (without one the interpolated normal is used as it is).
const uint MaterialFlagNormalTexture = 1u;

vec2 TransformUV(vec2 uv)
{
	return uv * u_Material.UVTransform.xy + u_Material.UVTransform.zw;
}

#endif
