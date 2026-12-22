#version 460
#extension GL_GOOGLE_include_directive : require

// The depth prepass of opaque materials: the surface's view-space normal. It is the mesh's normal, not the normal
// map's: the ambient occlusion compares it with the depth buffer, which knows the geometry only (D-069).

#include "Normals.glsl"

layout(location = 0) in vec3 v_ViewNormal;
// Read by the masked variant only; declared so that the stages' interfaces match.
layout(location = 1) in vec2 v_UV;
layout(location = 2) in float v_Alpha;

layout(location = 0) out vec2 o_Normal;

void main()
{
	// Back faces (of double-sided materials) show the surface from the other side.
	o_Normal = EncodeNormal(normalize(gl_FrontFacing ? v_ViewNormal : -v_ViewNormal));
}
