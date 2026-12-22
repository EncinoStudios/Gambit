#ifndef GAMBIT_EXPOSURE_GLSL
#define GAMBIT_EXPOSURE_GLSL

// Exposure in EV100 (D-046): the exposure that multiplies a luminance is 1 / (1.2 * 2^EV100).

float Luminance(vec3 color)
{
	return dot(color, vec3(0.2126, 0.7152, 0.0722));
}

// The largest value of the half float targets.
const float MaxHalfFloat = 65504.0;

// A color that later passes can add up and blur: black for NaN, which a broken asset can produce, and the largest value
// a half float holds for what is brighter (black would punch a hole into the sun).
vec3 Sanitize(vec3 color)
{
	return any(isnan(color)) ? vec3(0.0) : clamp(color, vec3(0.0), vec3(MaxHalfFloat));
}

#endif
