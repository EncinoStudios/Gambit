#version 460
#extension GL_GOOGLE_include_directive : require

// One 13-tap downsample of the bloom chain (Jimenez 2014): five overlapping 2 x 2 box averages.

#include "Exposure.glsl"

layout(set = 0, binding = 0) uniform texture2D u_Source;
layout(set = 0, binding = 1) uniform sampler u_Sampler; // linear, clamped

layout(std430, set = 0, binding = 2) readonly buffer ExposureBuffer
{
	float EV100;
} u_Exposure;

layout(push_constant) uniform DownsampleConstants
{
	uint First; // the source is the scene: tame bright pixels
	float PreExposureEV100;
} u_Constants;

layout(location = 0) in vec2 v_UV;

layout(location = 0) out vec4 o_Color;

vec3 Fetch(float x, float y)
{
	vec2 texel = 1.0 / vec2(textureSize(sampler2D(u_Source, u_Sampler), 0));
	return Sanitize(textureLod(sampler2D(u_Source, u_Sampler), v_UV + vec2(x, y) * texel, 0.0).rgb);
}

void main()
{
	vec3 a = Fetch(-2.0, -2.0);
	vec3 b = Fetch(0.0, -2.0);
	vec3 c = Fetch(2.0, -2.0);
	vec3 d = Fetch(-2.0, 0.0);
	vec3 e = Fetch(0.0, 0.0);
	vec3 f = Fetch(2.0, 0.0);
	vec3 g = Fetch(-2.0, 2.0);
	vec3 h = Fetch(0.0, 2.0);
	vec3 i = Fetch(2.0, 2.0);
	vec3 j = Fetch(-1.0, -1.0);
	vec3 k = Fetch(1.0, -1.0);
	vec3 l = Fetch(-1.0, 1.0);
	vec3 m = Fetch(1.0, 1.0);
	vec3 groups[5] = vec3[](
		(j + k + l + m) * 0.25, (a + b + d + e) * 0.25, (b + c + e + f) * 0.25, (d + e + g + h) * 0.25,
		(e + f + h + i) * 0.25);
	float weights[5] = float[](0.5, 0.125, 0.125, 0.125, 0.125);
	float correction = exp2(u_Constants.PreExposureEV100 - u_Exposure.EV100);
	vec3 sum = vec3(0.0);
	float total = 0.0;
	for (int index = 0; index < 5; ++index)
	{
		float weight = weights[index];
		if (u_Constants.First != 0u)
		{
			weight /= 1.0 + Luminance(groups[index]) * correction;
		}
		sum += groups[index] * weight;
		total += weight;
	}
	o_Color = vec4(sum / total, 1.0);
}
