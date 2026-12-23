#version 460
#extension GL_EXT_samplerless_texture_functions : require

// RenderDebugView::Edges: the edges that anti-aliasing finds, red at the left of a pixel and green at its top. The
// values are 0 or 1, which every target format stores alike.

layout(set = 0, binding = 0) uniform texture2D u_Edges;

layout(location = 0) out vec4 o_Color;

void main()
{
	o_Color = vec4(texelFetch(u_Edges, ivec2(gl_FragCoord.xy), 0).rg, 0.0, 1.0);
}
