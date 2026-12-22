#version 460
#extension GL_GOOGLE_include_directive : require

// The depth prepass of alpha-masked materials: discards what the forward pass would discard, and writes the normal
// like DepthPrepass.frag.

#include "Normals.glsl"
#include "MaterialData.glsl"
#include "SceneData.glsl"

layout(location = 0) in vec3 v_ViewNormal;
layout(location = 1) in vec2 v_UV;
layout(location = 2) in float v_Alpha;

layout(location = 0) out vec2 o_Normal;

void main()
{
	float alpha = u_Material.BaseColor.a * v_Alpha
		* texture(sampler2D(u_BaseColorTexture, u_BaseColorSampler), v_UV).a;
	if (alpha < u_Material.AlphaCutoff)
	{
		discard;
	}
	o_Normal = EncodeNormal(normalize(gl_FrontFacing ? v_ViewNormal : -v_ViewNormal));
}
