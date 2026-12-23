// The body of PBR.vert and PBRSkinned.vert (GB_SKINNED): world-space position, normal and tangent frame for lighting,
// material UVs.

#include "MaterialData.glsl"
#include "SceneData.glsl"

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec3 a_Normal;
layout(location = 2) in vec4 a_Tangent; // xyz: tangent, w: bitangent sign (MikkTSpace)
layout(location = 3) in vec2 a_UV0;
layout(location = 4) in vec2 a_UV1;
layout(location = 5) in vec4 a_Color;
#ifdef GB_SKINNED
#define GB_PALETTE_BINDING 6
#define GB_JOINTS_LOCATION 6
#include "Skinning.glsl"
#endif

layout(location = 0) out vec3 v_WorldPosition;
layout(location = 1) out vec3 v_Normal;
layout(location = 2) out vec4 v_Tangent;
layout(location = 3) out vec2 v_UV;
layout(location = 4) out vec4 v_Color;

// The depth prepass computes the same position: depth testing against it needs identical results.
invariant gl_Position;

void main()
{
#ifdef GB_SKINNED
	mat4 skin = GetSkinMatrix(u_Draw.JointOffset);
	vec4 position = skin * vec4(a_Position, 1.0);
	vec3 normal = SkinNormal(mat3(skin), a_Normal);
	vec3 tangent = mat3(skin) * a_Tangent.xyz;
	float bitangentSign = a_Tangent.w * GetSkinSign(mat3(skin));
#else
	vec4 position = vec4(a_Position, 1.0);
	vec3 normal = a_Normal;
	vec3 tangent = a_Tangent.xyz;
	float bitangentSign = a_Tangent.w;
#endif
	vec4 worldPosition = u_Draw.Model * position;
	gl_Position = u_Frame.ViewProjection * worldPosition;
	v_WorldPosition = worldPosition.xyz;
	// MikkTSpace bakes normal maps against a unit tangent frame, so the transformed vectors are normalized here, per
	// vertex: under a scale s the normal would have length 1 / s and the tangent s, weighting the map's components by
	// (s, 1, 1 / s). The pixel shader then uses the interpolated vectors as they are (MikkTSpace's convention). A zero
	// tangent gives NaN, which the pixel shader replaces with the plain normal.
	v_Normal = normalize(GetNormalMatrix() * normal);
	v_Tangent = vec4(normalize(mat3(u_Draw.Model) * tangent), bitangentSign * u_Draw.NormalMatrix[0].w);
	v_UV = TransformUV(a_UV0);
	v_Color = a_Color;
}
