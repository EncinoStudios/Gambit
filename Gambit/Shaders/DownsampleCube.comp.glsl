#version 460
#extension GL_EXT_samplerless_texture_functions : require

// One level of a cubemap's mip chain: every texel is the average of the 2 x 2 texels above it, face by face.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform texture2DArray u_Source; // the level above, six faces
layout(set = 0, binding = 1, rgba16f) uniform writeonly image2DArray o_Level;

void main()
{
	int size = imageSize(o_Level).x;
	ivec3 texel = ivec3(gl_GlobalInvocationID);
	if (texel.x >= size || texel.y >= size)
	{
		return;
	}
	ivec2 source = 2 * texel.xy;
	vec4 sum = texelFetch(u_Source, ivec3(source, texel.z), 0)
		+ texelFetch(u_Source, ivec3(source + ivec2(1, 0), texel.z), 0)
		+ texelFetch(u_Source, ivec3(source + ivec2(0, 1), texel.z), 0)
		+ texelFetch(u_Source, ivec3(source + ivec2(1, 1), texel.z), 0);
	imageStore(o_Level, texel, 0.25 * sum);
}
