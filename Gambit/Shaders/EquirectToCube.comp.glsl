#version 460
#extension GL_GOOGLE_include_directive : require

// Resamples an equirectangular environment into mip 0 of a cubemap, averaging Samples x Samples points per texel.

#include "CubeMap.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform texture2D u_Equirect;
layout(set = 0, binding = 1) uniform sampler u_EquirectSampler; // repeats horizontally, clamps vertically
layout(set = 0, binding = 2, rgba16f) uniform writeonly image2DArray o_Cube;

layout(push_constant) uniform EquirectConstants
{
	uint Samples;
} u_Constants;

void main()
{
	int size = imageSize(o_Cube).x;
	ivec3 texel = ivec3(gl_GlobalInvocationID);
	if (texel.x >= size || texel.y >= size)
	{
		return;
	}
	vec3 sum = vec3(0.0);
	for (uint y = 0u; y < u_Constants.Samples; ++y)
	{
		for (uint x = 0u; x < u_Constants.Samples; ++x)
		{
			vec2 offset = (vec2(x, y) + 0.5) / float(u_Constants.Samples);
			vec2 st = 2.0 * (vec2(texel.xy) + offset) / float(size) - 1.0;
			vec2 uv = EquirectFromDirection(CubeDirection(uint(texel.z), st));
			sum += textureLod(sampler2D(u_Equirect, u_EquirectSampler), uv, 0.0).rgb;
		}
	}
	imageStore(o_Cube, texel, vec4(sum / float(u_Constants.Samples * u_Constants.Samples), 1.0));
}
