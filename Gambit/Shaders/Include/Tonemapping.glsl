#ifndef GAMBIT_TONEMAPPING_GLSL
#define GAMBIT_TONEMAPPING_GLSL

// The tone curves: exposed linear colors to linear display colors in [0, 1]. The values match Gambit::Tonemapper.

const uint TonemapperACES = 0u;
const uint TonemapperKhronosPBRNeutral = 1u;
const uint TonemapperAgX = 2u;
const uint TonemapperReinhard = 3u;
const uint TonemapperNone = 4u;

// Narkowicz's fit of the ACES filmic curve (2015).
vec3 TonemapACESFitted(vec3 x)
{
	return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

// The Khronos PBR Neutral tone mapper, as specified.
vec3 TonemapKhronosPBRNeutral(vec3 color)
{
	const float startCompression = 0.8 - 0.04;
	const float desaturation = 0.15;
	float x = min(color.r, min(color.g, color.b));
	float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
	color -= offset;
	float peak = max(color.r, max(color.g, color.b));
	if (peak < startCompression)
	{
		return color;
	}
	float d = 1.0 - startCompression;
	float newPeak = 1.0 - d * d / (peak + d - startCompression);
	color *= newPeak / peak;
	float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
	return mix(color, vec3(newPeak), g);
}

// AgX (Sobotka), in Wrensch's minimal form: inset, log encoding, a polynomial of the default contrast curve, outset.
vec3 TonemapAgX(vec3 color)
{
	const mat3 inset = mat3(
		0.842479062253094, 0.0423282422610123, 0.0423756549057051,
		0.0784335999999992, 0.878468636469772, 0.0784336,
		0.0792237451477643, 0.0791661274605434, 0.879142973793104);
	const mat3 outset = mat3(
		1.19687900512017, -0.0528968517574562, -0.0529716355144438,
		-0.0980208811401368, 1.15190312639708, -0.0980434501171241,
		-0.0990297440797205, -0.0989611768448433, 1.15107367264116);
	const float minEv = -12.47393;
	const float maxEv = 4.026069;
	vec3 x = clamp(log2(max(inset * color, vec3(1e-10))), minEv, maxEv);
	x = (x - minEv) / (maxEv - minEv);
	vec3 x2 = x * x;
	vec3 x4 = x2 * x2;
	vec3 curve = 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
	// The curve yields display-encoded values; this pass hands on linear ones.
	return clamp(pow(max(outset * curve, vec3(0.0)), vec3(2.2)), 0.0, 1.0);
}

vec3 Tonemap(uint operator_, vec3 color)
{
	switch (operator_)
	{
		case TonemapperACES: return TonemapACESFitted(color);
		case TonemapperKhronosPBRNeutral: return TonemapKhronosPBRNeutral(color);
		case TonemapperAgX: return TonemapAgX(color);
		case TonemapperReinhard: return color / (1.0 + color);
		default: return clamp(color, 0.0, 1.0);
	}
}

#endif
