#version 460
#extension GL_GOOGLE_include_directive : require

// Forward PBR shading (glTF 2.0 metallic-roughness) of punctual lights in physical units plus the image-based
// light of the environment. The output is pre-exposed HDR luminance; alpha follows the material's alpha mode.

#include "Exposure.glsl"
#include "PBR.glsl"
#include "SceneData.glsl"
#include "Environment.glsl"
#include "MaterialData.glsl"
#include "Shadows.glsl"

layout(set = 2, binding = 5) uniform texture2D u_Occlusion; // r: visibility, at the view's size

layout(location = 0) in vec3 v_WorldPosition;
layout(location = 1) in vec3 v_Normal;
layout(location = 2) in vec4 v_Tangent;
layout(location = 3) in vec2 v_UV;
layout(location = 4) in vec4 v_Color;

layout(location = 0) out vec4 o_Color;

vec4 Sample(texture2D image, sampler imageSampler)
{
	return texture(sampler2D(image, imageSampler), v_UV);
}

void main()
{
	// The triangle's own normal (shadow bias works on the surface the maps saw, not on the interpolated normal),
	// on the side of the surface that is seen. Taken before the alpha test, where derivatives are still defined.
	vec3 faceNormal = normalize(cross(dFdx(v_WorldPosition), dFdy(v_WorldPosition)));
	if (any(isnan(faceNormal)))
	{
		faceNormal = vec3(0.0);
	}
	// (The mesh normal says which side: at silhouettes the view direction is too close to the triangle to tell.)
	if (dot(faceNormal, gl_FrontFacing ? v_Normal : -v_Normal) < 0.0)
	{
		faceNormal = -faceNormal;
	}
	Receiver receiver = MakeReceiver(v_WorldPosition, faceNormal, v_Normal);

	vec4 baseColor = u_Material.BaseColor * v_Color * Sample(u_BaseColorTexture, u_BaseColorSampler);
	if (u_Material.AlphaMode == AlphaModeMask && baseColor.a < u_Material.AlphaCutoff)
	{
		discard;
	}
	// The scene color's alpha is the coverage of the pixel, so it stays within 0..1.
	float alpha = u_Material.AlphaMode == AlphaModeBlend ? clamp(baseColor.a, 0.0, 1.0) : 1.0;

	vec4 metallicRoughness = Sample(u_MetallicRoughnessTexture, u_MetallicRoughnessSampler);
	float metallic = clamp(u_Material.Metallic * metallicRoughness.b, 0.0, 1.0);
	float roughness = clamp(u_Material.Roughness * metallicRoughness.g, MinRoughness, 1.0);
	vec3 diffuseColor = baseColor.rgb * (1.0 - metallic);
	vec3 f0 = mix(vec3(DielectricF0), baseColor.rgb, metallic);

	// The tangent frame (MikkTSpace): the bitangent comes from the interpolated, unnormalized normal and tangent.
	vec3 N = v_Normal;
	if ((u_Material.Flags & MaterialFlagNormalTexture) != 0u)
	{
		vec3 bitangent = v_Tangent.w * cross(v_Normal, v_Tangent.xyz);
		vec3 tangentNormal = Sample(u_NormalTexture, u_NormalSampler).xyz * 2.0 - 1.0;
		tangentNormal.xy *= u_Material.NormalScale;
		N = tangentNormal.x * v_Tangent.xyz + tangentNormal.y * bitangent + tangentNormal.z * v_Normal;
	}
	N = normalize(N);
	if (any(isnan(N)))
	{
		N = normalize(v_Normal);
	}
	// Back faces (of double-sided materials) show the surface from the other side: the whole frame flips.
	if (!gl_FrontFacing)
	{
		N = -N;
	}

	vec3 V = normalize(u_Frame.CameraPosition.xyz - v_WorldPosition);
	float NoV = clamp(dot(N, V), 1e-4, 1.0);
	vec2 table = SampleBrdfTable(NoV, roughness);
	EnergyBalance balance = BalanceEnergy(table, f0);
	vec3 color = vec3(0.0);
	bool receivesShadows = u_Draw.NormalMatrix[1].w > 0.5;
	for (uint index = 0u; index < u_Frame.LightCount; ++index)
	{
		GpuLight light = u_Lights.Lights[index];
		uint type = uint(light.PositionType.w);
		vec3 L;
		float attenuation = 1.0;
		if (type == LightTypeDirectional)
		{
			L = -light.DirectionRange.xyz;
		}
		else
		{
			vec3 toLight = light.PositionType.xyz - v_WorldPosition;
			float distanceSquared = dot(toLight, toLight);
			L = toLight * inversesqrt(max(distanceSquared, 1e-8));
			attenuation = DistanceAttenuation(distanceSquared, light.DirectionRange.w);
			if (type == LightTypeSpot)
			{
				float cosAngle = dot(-L, light.DirectionRange.xyz);
				float spot = clamp((cosAngle - light.Spot.x) * light.Spot.y, 0.0, 1.0);
				attenuation *= spot * spot;
			}
		}
		if (receivesShadows && light.Shadow.x >= 0.0 && attenuation > 0.0 && dot(N, L) > 0.0)
		{
			float visibility = type == LightTypeDirectional
				? SunVisibility(receiver, gl_FragCoord.xy)
				: LocalVisibility(light.Shadow, type == LightTypeSpot, light.PositionType.xyz, receiver,
					gl_FragCoord.xy);
			attenuation *= mix(1.0, visibility, light.Spot.z);
		}
		color += EvaluateBRDF(N, V, L, diffuseColor, f0, roughness, balance) * light.Color.rgb * attenuation;
	}

	float occlusion = mix(1.0, Sample(u_OcclusionTexture, u_OcclusionSampler).r, u_Material.OcclusionStrength);
	if (u_Frame.AmbientOcclusion != 0u && u_Draw.NormalMatrix[2].w > 0.5)
	{
		occlusion *= texelFetch(sampler2D(u_Occlusion, u_ShadowSampler), ivec2(gl_FragCoord.xy), 0).r;
	}
	color += EvaluateEnvironment(N, V, NoV, diffuseColor, f0, roughness, table, balance, occlusion);
	color += u_Material.Emissive.rgb * Sample(u_EmissiveTexture, u_EmissiveSampler).rgb * u_Frame.Exposure;

	// The highlight of the sun on a smooth surface exceeds what a half float holds.
	o_Color = vec4(Sanitize(color), alpha);
}
