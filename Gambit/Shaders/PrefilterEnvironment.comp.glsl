#version 460
#extension GL_GOOGLE_include_directive : require

// One level of the specular prefiltered environment (split sum, Karis 2013): the environment averaged over the GGX
// lobe of one roughness, seen head on (N = V = R). Each sample reads the source mip whose texels cover about as much
// solid angle as the sample stands for (Krivanek and Colbert), which keeps bright spots from turning into dots.

#include "CubeMap.glsl"
#include "PBR.glsl"
#include "Sampling.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform textureCube u_Source; // with its full mip chain
layout(set = 0, binding = 1) uniform sampler u_SourceSampler;
layout(set = 0, binding = 2, rgba16f) uniform writeonly image2DArray o_Level;

layout(push_constant) uniform PrefilterConstants
{
	float Roughness; // 0 copies the source
	uint SampleCount;
	float SourceSize; // texels per face side of the source's level 0
} u_Constants;

void main()
{
	int size = imageSize(o_Level).x;
	ivec3 texel = ivec3(gl_GlobalInvocationID);
	if (texel.x >= size || texel.y >= size)
	{
		return;
	}
	vec2 st = 2.0 * (vec2(texel.xy) + 0.5) / float(size) - 1.0;
	vec3 N = normalize(CubeDirection(uint(texel.z), st));
	if (u_Constants.Roughness <= 0.0)
	{
		float sourceLevel = max(log2(u_Constants.SourceSize / float(size)), 0.0);
		imageStore(o_Level, texel, vec4(textureLod(samplerCube(u_Source, u_SourceSampler), N, sourceLevel).rgb, 1.0));
		return;
	}

	vec3 up = abs(N.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
	vec3 tangent = normalize(cross(up, N));
	vec3 bitangent = cross(N, tangent);
	float alpha = u_Constants.Roughness * u_Constants.Roughness;
	float texelSolidAngle = 4.0 * EnvironmentPi / (6.0 * u_Constants.SourceSize * u_Constants.SourceSize);
	vec3 sum = vec3(0.0);
	float weight = 0.0;
	for (uint index = 0u; index < u_Constants.SampleCount; ++index)
	{
		// Centered: the points start at 0, which is the peak of the lobe, and would count it too much.
		vec2 xi = Hammersley(index, u_Constants.SampleCount) + 0.5 / float(u_Constants.SampleCount);
		float phi = 2.0 * EnvironmentPi * xi.x;
		float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (alpha * alpha - 1.0) * xi.y));
		float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));
		vec3 H = tangent * (sinTheta * cos(phi)) + bitangent * (sinTheta * sin(phi)) + N * cosTheta;
		vec3 L = 2.0 * cosTheta * H - N;
		float NoL = dot(N, L);
		if (NoL <= 0.0)
		{
			continue;
		}
		// The density of L: D(h) NoH / (4 VoH), and VoH = NoH because V = N.
		float pdf = DistributionGGX(cosTheta, alpha) / 4.0;
		float sampleSolidAngle = 1.0 / (float(u_Constants.SampleCount) * pdf);
		float level = max(0.5 * log2(sampleSolidAngle / texelSolidAngle) + 1.0, 0.0);
		sum += textureLod(samplerCube(u_Source, u_SourceSampler), L, level).rgb * NoL;
		weight += NoL;
	}
	imageStore(o_Level, texel, vec4(sum / max(weight, 1e-6), 1.0));
}
