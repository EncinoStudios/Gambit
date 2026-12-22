#version 460

// Opaque shadow casters: positions into a shadow map, depth only.

layout(push_constant) uniform ShadowDrawConstants
{
	mat4 ClipFromModel; // the map's projection times the model matrix
} u_Draw;

layout(location = 0) in vec3 a_Position;

void main()
{
	gl_Position = u_Draw.ClipFromModel * vec4(a_Position, 1.0);
}
