#ifndef GAMBIT_SAMPLING_GLSL
#define GAMBIT_SAMPLING_GLSL

// Low-discrepancy sample points for the integrals of image-based lighting.

float RadicalInverse(uint bits)
{
	return float(bitfieldReverse(bits)) * 2.3283064365386963e-10; // / 2^32
}

vec2 Hammersley(uint index, uint count)
{
	return vec2(float(index) / float(count), RadicalInverse(index));
}

#endif
