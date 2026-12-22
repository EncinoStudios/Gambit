#version 460
#extension GL_GOOGLE_include_directive : require

// Moves the view's exposure towards the one that shows the mean log luminance of the picture's middle percentiles as
// middle grey: EV100 = log2(L * 100 / 12.5).

#include "LuminanceData.glsl"

layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;

const float LowPercentile = 0.1;
const float HighPercentile = 0.9;

void main()
{
	float total = 0.0;
	for (uint bin = 1u; bin < 256u; ++bin)
	{
		total += float(u_Histogram.Bins[bin]);
	}
	float low = total * LowPercentile;
	float high = total * HighPercentile;
	float before = 0.0;
	float weight = 0.0;
	float sum = 0.0;
	for (uint bin = 1u; bin < 256u; ++bin)
	{
		float count = float(u_Histogram.Bins[bin]);
		// The part of this bin's pixels that lies between the percentiles.
		float inside = max(min(before + count, high) - max(before, low), 0.0);
		sum += inside * (MinLogLuminance + (float(bin - 1u) + 0.5) / 255.0 * LogLuminanceRange);
		weight += inside;
		before += count;
	}
	// An all black picture says nothing: the exposure stays.
	float target = weight > 0.0 ? sum / weight + 3.0 : u_Exposure.EV100;
	target = clamp(target, u_Constants.MinEV100, u_Constants.MaxEV100);
	u_Exposure.EV100 = u_Constants.Blend >= 1.0 ? target : mix(u_Exposure.EV100, target, u_Constants.Blend);
}
