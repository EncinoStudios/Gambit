#version 460
#extension GL_GOOGLE_include_directive : require

// Discards what the alpha test of a masked material discards, so that it casts no shadow there.

#include "MaterialData.glsl"

layout(location = 0) in vec2 v_UV;
layout(location = 1) in float v_Alpha;

void main()
{
	float alpha = u_Material.BaseColor.a * v_Alpha
		* texture(sampler2D(u_BaseColorTexture, u_BaseColorSampler), TransformUV(v_UV)).a;
	if (alpha < u_Material.AlphaCutoff)
	{
		discard;
	}
}
