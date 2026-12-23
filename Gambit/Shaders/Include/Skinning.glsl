#ifndef GAMBIT_SKINNING_GLSL
#define GAMBIT_SKINNING_GLSL

// Linear blend skinning (D-120). The including vertex shader defines GB_PALETTE_BINDING (the binding of the joint
// matrices in set 0) and GB_JOINTS_LOCATION (the first of the two skinning attributes).

// Joint model matrix times inverse bind matrix, for every joint of every skinned draw of the frame.
layout(std430, set = 0, binding = GB_PALETTE_BINDING) readonly buffer JointPalette
{
	mat4 Matrices[];
} u_Joints;

layout(location = GB_JOINTS_LOCATION) in uvec4 a_Joints;
layout(location = GB_JOINTS_LOCATION + 1) in vec4 a_Weights; // sum to 1

// The blend of the vertex's four joint matrices; `offset` is where the draw's palette starts.
mat4 GetSkinMatrix(uint offset)
{
	return a_Weights.x * u_Joints.Matrices[offset + a_Joints.x] + a_Weights.y * u_Joints.Matrices[offset + a_Joints.y]
		+ a_Weights.z * u_Joints.Matrices[offset + a_Joints.z] + a_Weights.w * u_Joints.Matrices[offset + a_Joints.w];
}

// -1 for a skin matrix that mirrors, which flips the bitangent; else 1.
float GetSkinSign(mat3 skin)
{
	return dot(skin[0], cross(skin[1], skin[2])) < 0.0 ? -1.0 : 1.0;
}

// A normal under the skin matrix: by its cofactor matrix, which is right under scales that differ per axis and needs no
// inverse. A matrix that flattens the normal away leaves it as it was.
vec3 SkinNormal(mat3 skin, vec3 normal)
{
	mat3 cofactor = mat3(cross(skin[1], skin[2]), cross(skin[2], skin[0]), cross(skin[0], skin[1]));
	vec3 result = GetSkinSign(skin) * (cofactor * normal);
	return dot(result, result) > 0.0 ? result : normal;
}

#endif
