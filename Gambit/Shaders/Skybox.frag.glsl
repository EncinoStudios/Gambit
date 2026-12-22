#version 460
#extension GL_GOOGLE_include_directive : require

// The environment as the background: the direction of each pixel's ray looked up in the prefiltered cubemap.

#include "Exposure.glsl"
#include "SceneData.glsl"

layout(location = 0) in vec2 v_UV;

layout(location = 0) out vec4 o_Color;

void main()
{
	vec2 ndc = vec2(2.0 * v_UV.x - 1.0, 1.0 - 2.0 * v_UV.y);
	// Two points of the ray (near plane and beyond): right for perspective and orthographic projections.
	vec4 near = u_Frame.SkyFromClip * vec4(ndc, 1.0, 1.0);
	vec4 beyond = u_Frame.SkyFromClip * vec4(ndc, 0.5, 1.0);
	vec3 direction = normalize(beyond.xyz / beyond.w - near.xyz / near.w);
	vec3 radiance = textureLod(
		samplerCube(u_EnvironmentCube, u_EnvironmentSampler), ToEnvironment(direction), u_Frame.Skybox.x).rgb;
	o_Color = vec4(Sanitize(radiance * u_Frame.Environment.x), 1.0);
}
