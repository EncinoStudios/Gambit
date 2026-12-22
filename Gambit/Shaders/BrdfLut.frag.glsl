#version 460
#extension GL_GOOGLE_include_directive : require

// The environment BRDF table of the split-sum approximation: for u = NoV and v = perceptual roughness, the factors
// (A, B) with which a surface of reflectance f0 returns f0 * A + B of a uniform environment. The BRDF is the one of
// PBR.glsl (GGX, height-correlated Smith, Schlick), integrated by sampling the normals visible from V (Heitz 2018),
// which stays accurate at grazing angles.

#include "Sampling.glsl"

layout(location = 0) in vec2 v_UV;

layout(location = 0) out vec2 o_Color;

const float BrdfPi = 3.14159265358979;
const uint SampleCount = 1024u;

// Smith's auxiliary function of GGX for a direction with cosine `NoX`.
float Lambda(float NoX, float alpha)
{
	float tan2 = max(1.0 - NoX * NoX, 0.0) / max(NoX * NoX, 1e-8);
	return 0.5 * (sqrt(1.0 + alpha * alpha * tan2) - 1.0);
}

vec3 SampleVisibleNormal(vec3 V, float alpha, vec2 xi)
{
	// The view direction in the space where the distribution is a hemisphere, a basis around it, a point of its
	// projected disk, and back.
	vec3 stretched = normalize(vec3(alpha * V.x, alpha * V.y, V.z));
	float lengthSquared = stretched.x * stretched.x + stretched.y * stretched.y;
	vec3 t1 = lengthSquared > 0.0 ? vec3(-stretched.y, stretched.x, 0.0) * inversesqrt(lengthSquared)
								  : vec3(1.0, 0.0, 0.0);
	vec3 t2 = cross(stretched, t1);
	float radius = sqrt(xi.x);
	float phi = 2.0 * BrdfPi * xi.y;
	float x = radius * cos(phi);
	float y = radius * sin(phi);
	float blend = 0.5 * (1.0 + stretched.z);
	y = mix(sqrt(max(1.0 - x * x, 0.0)), y, blend);
	vec3 normal = x * t1 + y * t2 + sqrt(max(1.0 - x * x - y * y, 0.0)) * stretched;
	return normalize(vec3(alpha * normal.x, alpha * normal.y, max(normal.z, 0.0)));
}

void main()
{
	float NoV = v_UV.x;
	float alpha = v_UV.y * v_UV.y;
	vec3 V = vec3(sqrt(max(1.0 - NoV * NoV, 0.0)), 0.0, NoV);
	float lambdaV = Lambda(NoV, alpha);
	vec2 sum = vec2(0.0);
	for (uint index = 0u; index < SampleCount; ++index)
	{
		vec3 H = SampleVisibleNormal(V, alpha, Hammersley(index, SampleCount));
		vec3 L = reflect(-V, H);
		if (L.z <= 0.0)
		{
			continue;
		}
		// The estimator of the visible-normal density is F * G2 / G1(V).
		float weight = (1.0 + lambdaV) / (1.0 + lambdaV + Lambda(L.z, alpha));
		float fresnel = pow(1.0 - clamp(dot(V, H), 0.0, 1.0), 5.0);
		sum += weight * vec2(1.0 - fresnel, fresnel);
	}
	o_Color = sum / float(SampleCount);
}
