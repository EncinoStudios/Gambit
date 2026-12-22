#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require

// The output pass (D-049): exposes the pre-exposed scene color, mixes the bloom in, grades and tone maps it, and
// encodes it as sRGB for UNORM targets (sRGB targets encode in hardware).

#include "ColorSpace.glsl"
#include "Exposure.glsl"
#include "Tonemapping.glsl"

layout(set = 0, binding = 0) uniform texture2D u_SceneColor;
layout(set = 0, binding = 1) uniform texture2D u_Bloom;
layout(set = 0, binding = 2) uniform sampler u_Sampler; // linear, clamped

layout(std430, set = 0, binding = 3) readonly buffer ExposureBuffer
{
	float EV100;
} u_Exposure;

layout(push_constant) uniform TonemapConstants
{
	uint EncodeSrgb;
	uint Operator;
	float PreExposureEV100;
	float ExposureCompensation;
	float BloomIntensity;
	float Contrast;
	float Saturation;
	float Temperature;
	float Tint;
} u_Tonemap;

layout(location = 0) in vec2 v_UV;

layout(location = 0) out vec4 o_Color;

const float MiddleGrey = 0.18;

void main()
{
	vec3 color = Sanitize(texelFetch(u_SceneColor, ivec2(gl_FragCoord.xy), 0).rgb);
	if (u_Tonemap.BloomIntensity > 0.0)
	{
		vec3 bloom = Sanitize(textureLod(sampler2D(u_Bloom, u_Sampler), v_UV, 0.0).rgb);
		color = mix(color, bloom, u_Tonemap.BloomIntensity);
	}
	color *= exp2(u_Tonemap.PreExposureEV100 - u_Exposure.EV100 + u_Tonemap.ExposureCompensation);
	color = Sanitize(color); // the steps below multiply it further and the curves square it

	// White balance: warmer takes from blue and gives to red, a positive tint takes from green; a grey keeps its
	// luminance.
	vec3 balance = vec3(
		1.0 + 0.25 * u_Tonemap.Temperature, 1.0 - 0.25 * u_Tonemap.Tint, 1.0 - 0.25 * u_Tonemap.Temperature);
	color *= balance / Luminance(balance);
	color = max(mix(vec3(Luminance(color)), color, u_Tonemap.Saturation), vec3(0.0));
	if (u_Tonemap.Contrast != 1.0)
	{
		// The smallest value keeps the power defined for black.
		color = MiddleGrey * pow(max(color / MiddleGrey, vec3(1e-6)), vec3(u_Tonemap.Contrast));
	}
	color = Sanitize(color);

	color = Tonemap(u_Tonemap.Operator, color);
	o_Color = vec4(u_Tonemap.EncodeSrgb != 0u ? LinearToSrgb(color) : color, 1.0);
}
