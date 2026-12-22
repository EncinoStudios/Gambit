#ifndef GAMBIT_ENVIRONMENT_GLSL
#define GAMBIT_ENVIRONMENT_GLSL

// Image-based lighting by the split-sum approximation (D-048). Needs SceneData.glsl.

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

// The light of the environment a surface sends towards V, pre-exposed. `ambientOcclusion` is how much of its
// surroundings the surface sees; screen-space occlusion multiplies into it.
vec3 EvaluateEnvironment(vec3 N, vec3 V, vec3 diffuseColor, vec3 f0, float roughness, float ambientOcclusion)
{
	if (u_Frame.Environment.x <= 0.0)
	{
		return vec3(0.0);
	}
	float NoV = clamp(dot(N, V), 1e-4, 1.0);
	vec2 brdf = textureLod(sampler2D(u_BrdfLut, u_EnvironmentSampler), vec2(NoV, roughness), 0.0).rg;
	vec3 single = f0 * brdf.x + brdf.y;
	// The table counts one bounce off the microfacets; rough surfaces lose what bounces more than once. Give it back,
	// tinted by the average reflectance, as light from all around (Fdez-Aguera 2019): a white metal in a white
	// environment returns all of it at every roughness.
	float lost = max(1.0 - (brdf.x + brdf.y), 0.0);
	vec3 average = f0 + (1.0 - f0) / 21.0;
	vec3 multiple = single * average / (1.0 - lost * average) * lost;
	vec3 prefiltered = textureLod(
		samplerCube(u_EnvironmentCube, u_EnvironmentSampler), ToEnvironment(reflect(-V, N)),
		roughness * u_Frame.Environment.w).rgb;
	vec3 irradiance = EnvironmentIrradiance(ToEnvironment(N));
	// What the surface does not reflect it may scatter.
	vec3 diffuse = (multiple + diffuseColor * (1.0 - single - multiple)) * irradiance;
	vec3 specular = single * prefiltered;
	vec3 light = diffuse * ambientOcclusion + specular * SpecularOcclusion(NoV, ambientOcclusion, roughness);
	return light * u_Frame.Environment.x;
}

#endif
