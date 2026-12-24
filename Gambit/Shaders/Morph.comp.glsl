#version 460

// Applies morph targets (D-140) to the copy of a mesh's streams: one dispatch per active target adds its deltas, which
// move each vertex at most once, and a last one makes the normals and tangents unit length again.

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

struct MorphDelta
{
	uint Vertex;
	float Position[3];
	float Normal[3];
	float Tangent[3];
};

layout(set = 0, binding = 0, std430) readonly buffer MorphDeltas
{
	MorphDelta Deltas[];
}
u_Deltas;

// The streams as floats: three per position, and per vertex of the attributes (Gpu::VertexAttributes) fifteen, which
// start with the normal and the tangent.
layout(set = 0, binding = 1, std430) readonly buffer BaseAttributes
{
	float Values[];
}
u_BaseAttributes;

layout(set = 0, binding = 2, std430) buffer Positions
{
	float Values[];
}
o_Positions;

layout(set = 0, binding = 3, std430) buffer Attributes
{
	float Values[];
}
o_Attributes;

layout(push_constant) uniform Constants
{
	uint Normalize;
	uint First;
	uint Count;
	float Weight;
}
u_Constants;

const uint AttributeStride = 15u;

// The vector at `offset` of the attributes, unit length; the mesh's own one if the targets cancel it.
void Renormalize(uint offset)
{
	vec3 value =
		vec3(o_Attributes.Values[offset], o_Attributes.Values[offset + 1u], o_Attributes.Values[offset + 2u]);
	float lengthSquared = dot(value, value);
	if (lengthSquared > 1e-12)
	{
		value *= inversesqrt(lengthSquared);
	}
	else
	{
		value = vec3(
			u_BaseAttributes.Values[offset], u_BaseAttributes.Values[offset + 1u],
			u_BaseAttributes.Values[offset + 2u]);
	}
	for (uint i = 0u; i < 3u; ++i)
	{
		o_Attributes.Values[offset + i] = value[i];
	}
}

void main()
{
	if (gl_GlobalInvocationID.x >= u_Constants.Count)
	{
		return;
	}
	uint index = u_Constants.First + gl_GlobalInvocationID.x;
	if (u_Constants.Normalize != 0u)
	{
		Renormalize(index * AttributeStride);
		Renormalize(index * AttributeStride + 3u);
		return;
	}
	MorphDelta delta = u_Deltas.Deltas[index];
	for (uint i = 0u; i < 3u; ++i)
	{
		o_Positions.Values[delta.Vertex * 3u + i] += u_Constants.Weight * delta.Position[i];
		o_Attributes.Values[delta.Vertex * AttributeStride + i] += u_Constants.Weight * delta.Normal[i];
		o_Attributes.Values[delta.Vertex * AttributeStride + 3u + i] += u_Constants.Weight * delta.Tangent[i];
	}
}
