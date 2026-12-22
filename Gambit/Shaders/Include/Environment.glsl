#ifndef GAMBIT_ENVIRONMENT_GLSL
#define GAMBIT_ENVIRONMENT_GLSL

// Image-based lighting by the split-sum approximation (D-048). Needs SceneData.glsl and PBR.glsl.

// The irradiance / pi a surface facing `normal` (in the environment's frame) receives: the environment's spherical
// harmonics, in the order of EvaluateSHBasis (Renderer/EnvironmentMap.cpp).
vec3 EnvironmentIrradiance(vec3 normal)
{
	vec3 n = normal;
	vec3 result = u_Frame.Irradiance[0].rgb * 0.282095
		+ u_Frame.Irradiance[1].rgb * (0.488603 * n.y)
		+ u_Frame.Irradiance[2].rgb * (0.488603 * n.z)
		+ u_Frame.Irradiance[3].rgb * (0.488603 * n.x)
		+ u_Frame.Irradiance[4].rgb * (1.092548 * n.x * n.y)
		+ u_Frame.Irradiance[5].rgb * (1.092548 * n.y * n.z)
		+ u_Frame.Irradiance[6].rgb * (0.315392 * (3.0 * n.z * n.z - 1.0))
		+ u_Frame.Irradiance[7].rgb * (1.092548 * n.x * n.z)
		+ u_Frame.Irradiance[8].rgb * (0.546274 * (n.x * n.x - n.y * n.y));
	return max(result, vec3(0.0));
}

// How much of the reflected environment an occluded surface still sees (Lagarde and de Rousiers 2014).
float SpecularOcclusion(float NoV, float ambientOcclusion, float roughness)
{
	return clamp(pow(NoV + ambientOcclusion, exp2(-16.0 * roughness - 1.0)) - 1.0 + ambientOcclusion, 0.0, 1.0);
}

// The factors (A, B) with which a surface of reflectance f0 returns f0 * A + B of a uniform environment in one bounce.
vec2 SampleBrdfTable(float NoV, float roughness)
{
	return textureLod(sampler2D(u_BrdfLut, u_EnvironmentSampler), vec2(NoV, roughness), 0.0).rg;
}

// The light of the environment a surface sends towards V, pre-exposed. `table` is the surface's entry of the BRDF table
// and `balance` what follows from it; `ambientOcclusion` is how much of its surroundings the surface sees: screen-space
// occlusion multiplies into it.
vec3 EvaluateEnvironment(
	vec3 N, vec3 V, float NoV, vec3 diffuseColor, vec3 f0, float roughness, vec2 table, EnergyBalance balance,
	float ambientOcclusion)
{
	if (u_Frame.Environment.x <= 0.0)
	{
		return vec3(0.0);
	}
	vec3 single = f0 * table.x + table.y;
	// What bounces more than once between rough microfacets leaves in all directions, so it is made of light from all
	// around rather than of the reflection (Fdez-Aguera 2019). It is as much as the lights' lobes get: a rough metal looks
	// the same under a lamp and under a sky.
	vec3 multiple = single * (balance.Specular - 1.0);
	vec3 prefiltered = textureLod(
		samplerCube(u_EnvironmentCube, u_EnvironmentSampler), ToEnvironment(reflect(-V, N)),
		roughness * u_Frame.Environment.w).rgb;
	vec3 irradiance = EnvironmentIrradiance(ToEnvironment(N));
	vec3 diffuse = (multiple + diffuseColor * balance.Diffuse) * irradiance;
	vec3 specular = single * prefiltered;
	vec3 light = diffuse * ambientOcclusion + specular * SpecularOcclusion(NoV, ambientOcclusion, roughness);
	return light * u_Frame.Environment.x;
}

#endif
