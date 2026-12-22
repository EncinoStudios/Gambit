#version 460

// Alpha-masked shadow casters: like ShadowDepth.vert, with what the alpha test reads.

layout(push_constant) uniform ShadowDrawConstants
{
	mat4 ClipFromModel;
} u_Draw;

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec2 a_UV0;
layout(location = 2) in vec4 a_Color;

layout(location = 0) out vec2 v_UV;
layout(location = 1) out float v_Alpha;

void main()
{
	gl_Position = u_Draw.ClipFromModel * vec4(a_Position, 1.0);
	v_UV = a_UV0;
	v_Alpha = a_Color.a;
}
