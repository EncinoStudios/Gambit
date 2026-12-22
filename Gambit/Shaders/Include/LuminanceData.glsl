#ifndef GAMBIT_LUMINANCE_DATA_GLSL
#define GAMBIT_LUMINANCE_DATA_GLSL

// The bindings of the two auto exposure shaders (AutoExposurePass).

#include "Exposure.glsl"

layout(set = 0, binding = 0) uniform texture2D u_SceneColor;

layout(std430, set = 0, binding = 1) buffer HistogramBuffer
{
	uint Bins[256]; // bin 0: black; the others split the log2 luminance range below evenly
} u_Histogram;

layout(std430, set = 0, binding = 2) buffer ExposureBuffer
{
	float EV100;
} u_Exposure;

layout(push_constant) uniform AutoExposureConstants
{
	float PreExposureEV100;
	float MinEV100;
	float MaxEV100;
	float Blend;
} u_Constants;

const float MinLogLuminance = -16.0; // log2 of cd/m^2
const float LogLuminanceRange = 40.0;

#endif
