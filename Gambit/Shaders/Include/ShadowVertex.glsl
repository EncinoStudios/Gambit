// The body of the shadow casters' vertex shaders: ShadowDepth.vert, ShadowDepthSkinned.vert (GB_SKINNED) and, with what
// the alpha test reads (GB_MASKED), ShadowDepthMasked.vert and ShadowDepthMaskedSkinned.vert.

layout(push_constant) uniform ShadowDrawConstants
{
	mat4 ClipFromModel; // the map's projection times the model matrix
	uint JointOffset;   // skinned: where the draw's joint matrices start
} u_Draw;

layout(location = 0) in vec3 a_Position;
#ifdef GB_MASKED
layout(location = 1) in vec2 a_UV0;
layout(location = 2) in vec4 a_Color;

layout(location = 0) out vec2 v_UV;
layout(location = 1) out float v_Alpha;
#endif
#ifdef GB_SKINNED
#define GB_PALETTE_BINDING 1
#ifdef GB_MASKED
#define GB_JOINTS_LOCATION 3
#else
#define GB_JOINTS_LOCATION 1
#endif
#include "Skinning.glsl"
#endif

void main()
{
#ifdef GB_SKINNED
	gl_Position = u_Draw.ClipFromModel * (GetSkinMatrix(u_Draw.JointOffset) * vec4(a_Position, 1.0));
#else
	gl_Position = u_Draw.ClipFromModel * vec4(a_Position, 1.0);
#endif
#ifdef GB_MASKED
	v_UV = a_UV0;
	v_Alpha = a_Color.a;
#endif
}
