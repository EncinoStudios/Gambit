// The body of DepthPrepass.vert and DepthPrepassSkinned.vert (GB_SKINNED): the position exactly as PBRVertex.glsl
// computes it, the view-space normal, and the UV and vertex alpha for alpha-masked materials. The input layout holds
// only these attributes (MeshPipelines), so the locations differ from PBR.vert's.

#include "MaterialData.glsl"
#include "SceneData.glsl"

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec3 a_Normal;
layout(location = 2) in vec2 a_UV0;
layout(location = 3) in vec4 a_Color;
#ifdef GB_SKINNED
#define GB_PALETTE_BINDING 6
#define GB_JOINTS_LOCATION 4
#include "Skinning.glsl"
#endif

layout(location = 0) out vec3 v_ViewNormal;
layout(location = 1) out vec2 v_UV;
layout(location = 2) out float v_Alpha;

invariant gl_Position;

void main()
{
#ifdef GB_SKINNED
	mat4 skin = GetSkinMatrix(u_Draw.JointOffset);
	vec4 position = skin * vec4(a_Position, 1.0);
	vec3 normal = SkinNormal(mat3(skin), a_Normal);
#else
	vec4 position = vec4(a_Position, 1.0);
	vec3 normal = a_Normal;
#endif
	vec4 worldPosition = u_Draw.Model * position;
	gl_Position = u_Frame.ViewProjection * worldPosition;
	v_ViewNormal = mat3(u_Frame.View) * normalize(GetNormalMatrix() * normal);
	v_UV = TransformUV(a_UV0);
	v_Alpha = a_Color.a;
}
