#ifndef GAMBIT_EXPOSURE_GLSL
#define GAMBIT_EXPOSURE_GLSL

// Exposure in EV100 (D-046): the exposure that multiplies a luminance is 1 / (1.2 * 2^EV100).

float Luminance(vec3 color)
{
	return dot(color, vec3(0.2126, 0.7152, 0.0722));
}

// Black for NaN and infinity, which a broken asset can produce and which must not spread through later passes.
vec3 Sanitize(vec3 color)
{
	return any(isnan(color)) || any(isinf(color)) ? vec3(0.0) : max(color, vec3(0.0));
}

#endif
