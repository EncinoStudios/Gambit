#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require

// Counts the scene's pixels by the log of their luminance in cd/m^2.

#include "LuminanceData.glsl"

layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;

void main()
{
	ivec2 size = textureSize(u_SceneColor, 0);
	ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
	if (texel.x >= size.x || texel.y >= size.y)
	{
		return;
	}
	vec4 scene = texelFetch(u_SceneColor, texel, 0);
	// Pixels that show the background (D-068), which is no light, are not metered.
	if (scene.a < 0.999)
	{
		return;
	}
	float exposed = Luminance(Sanitize(scene.rgb));
	uint bin = 0u;
	if (exposed > 0.0)
	{
		float logLuminance = log2(exposed * 1.2) + u_Constants.PreExposureEV100;
		float position = clamp((logLuminance - MinLogLuminance) / LogLuminanceRange, 0.0, 1.0);
		bin = 1u + uint(min(position * 255.0, 254.0));
	}
	atomicAdd(u_Histogram.Bins[bin], 1u);
}
