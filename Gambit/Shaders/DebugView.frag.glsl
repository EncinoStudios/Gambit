#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require

// Shows what the renderer computed instead of the picture (RenderDebugView). The values are display values: a normal of
// (0, 0, 1) is the 8-bit color (128, 128, 255) in every target format.

#include "ColorSpace.glsl"
#include "Normals.glsl"

layout(set = 0, binding = 0) uniform texture2D u_Depth;
layout(set = 0, binding = 1) uniform texture2D u_Normals;

layout(push_constant) uniform DebugViewConstants
{
	uint Mode;       // RenderDebugView
	uint EncodeSrgb; // the target is UNORM
} u_Debug;

layout(location = 0) out vec4 o_Color;

const uint ModeNormals = 1u;

void main()
{
	ivec2 texel = ivec2(gl_FragCoord.xy);
	vec3 shown = vec3(0.0);
	if (u_Debug.Mode == ModeNormals && texelFetch(u_Depth, texel, 0).r > 0.0)
	{
		shown = DecodeNormal(texelFetch(u_Normals, texel, 0).rg) * 0.5 + 0.5;
	}
	o_Color = vec4(u_Debug.EncodeSrgb != 0u ? shown : SrgbToLinear(shown), 1.0);
}
