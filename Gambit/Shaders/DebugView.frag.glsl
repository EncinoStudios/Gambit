#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require

// Shows what the renderer computed instead of the picture (RenderDebugView). The values are display values: a normal of
// (0, 0, 1) is the 8-bit color (128, 128, 255) in every target format.

#include "ColorSpace.glsl"
#include "Normals.glsl"
#include "SceneData.glsl"
#include "Shadows.glsl"

layout(set = 1, binding = 0) uniform texture2D u_Depth;
layout(set = 1, binding = 1) uniform texture2D u_Normals;

layout(location = 0) in vec2 v_UV;

layout(location = 0) out vec4 o_Color;

const uint ModeCascades = 1u;
const uint ModeShadowMap = 2u;
const uint ModeNormals = 3u;
const uint ModeAmbientOcclusion = 4u;

layout(set = 2, binding = 5) uniform texture2D u_Occlusion;

const vec3 CascadeColors[4] = vec3[](
	vec3(1.0, 0.3, 0.3), vec3(0.3, 1.0, 0.3), vec3(0.3, 0.3, 1.0), vec3(1.0, 1.0, 0.3));
const vec3 BeyondShadows = vec3(0.5);

// The world position of the surface at this pixel.
vec3 WorldPosition(float depth)
{
	vec2 ndc = vec2(2.0 * v_UV.x - 1.0, 1.0 - 2.0 * v_UV.y);
	vec4 world = u_Frame.WorldFromClip * vec4(ndc, depth, 1.0);
	return world.xyz / world.w;
}

vec3 ShowCascades(float depth, ivec2 texel)
{
	vec3 position = WorldPosition(depth);
	float viewDepth = -(u_Frame.View * vec4(position, 1.0)).z;
	uint index = SelectCascade(viewDepth);
	if (index >= uint(u_Shadow.Sun.x))
	{
		return BeyondShadows;
	}
	vec3 color = CascadeColors[index];
	float blend = CascadeBlendWeight(index, viewDepth);
	if (blend > 0.0)
	{
		color = mix(color, CascadeColors[index + 1u], blend);
	}
	// The surface's normal in the world: the view's normals turned back (the view matrix is a rotation).
	vec3 normal = transpose(mat3(u_Frame.View)) * DecodeNormal(texelFetch(u_Normals, texel, 0).rg);
	// No sun reaches a surface that is turned away from it; the maps only say so beyond their bias.
	Receiver receiver = Receiver(position, normal, normal, 0.0, 0.0);
	float visibility = dot(normal, u_Shadow.SunDirection.xyz) > 0.0 ? SunVisibility(receiver, gl_FragCoord.xy) : 0.0;
	return color * (0.3 + 0.7 * visibility);
}

// The four cascade maps as tiles of the picture.
vec3 ShowShadowMap()
{
	vec2 tiled = v_UV * 2.0;
	ivec2 tile = ivec2(tiled);
	uint layer = uint(tile.y * 2 + tile.x);
	if (layer >= uint(u_Shadow.Sun.x))
	{
		return vec3(0.0);
	}
	return vec3(textureLod(sampler2DArray(u_CascadeMaps, u_ShadowSampler), vec3(fract(tiled), layer), 0.0).r);
}

void main()
{
	ivec2 texel = ivec2(gl_FragCoord.xy);
	float depth = texelFetch(u_Depth, texel, 0).r;
	vec3 shown = vec3(0.0);
	if (u_Frame.DebugView == ModeShadowMap)
	{
		shown = ShowShadowMap();
	}
	else if (depth > 0.0)
	{
		if (u_Frame.DebugView == ModeCascades)
		{
			shown = ShowCascades(depth, texel);
		}
		else if (u_Frame.DebugView == ModeNormals)
		{
			shown = DecodeNormal(texelFetch(u_Normals, texel, 0).rg) * 0.5 + 0.5;
		}
		else if (u_Frame.DebugView == ModeAmbientOcclusion)
		{
			shown = vec3(u_Frame.AmbientOcclusion != 0u ? texelFetch(u_Occlusion, texel, 0).r : 1.0);
		}
	}
	o_Color = vec4(u_Frame.DebugEncodeSrgb != 0u ? shown : SrgbToLinear(shown), 1.0);
}
