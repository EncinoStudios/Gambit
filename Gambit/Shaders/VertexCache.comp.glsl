#version 460

// Plays a vertex cache (D-141): writes the positions, normals and tangents of a mesh between two frames into the
// streams that every later pass draws. The frames are in the order of the mesh's vertices, as the cache stores them.

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

// Three words per vertex: position x and y, position z, and the two parts of the octahedral normal, 16 bits each.
layout(set = 0, binding = 0, std430) readonly buffer Frames
{
	uint Words[];
}
u_Frames;

// As Morph.comp.glsl: per vertex of the attributes fifteen floats, which start with the normal and the tangent.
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
	vec4 FromMin;    // w: how far towards the second frame
	vec4 FromExtent;
	vec4 ToMin;
	vec4 ToExtent;
	uint FromVertex; // where the two frames start in u_Frames, in vertices
	uint ToVertex;
	uint First;
	uint Count;
}
u_Constants;

const uint AttributeStride = 15u;

vec3 Position(uint vertex, vec3 minimum, vec3 extent)
{
	uint xy = u_Frames.Words[vertex * 3u];
	uint z = u_Frames.Words[vertex * 3u + 1u];
	return minimum + extent * (vec3(float(xy & 0xFFFFu), float(xy >> 16), float(z & 0xFFFFu)) / 65535.0);
}

float SignOf(float value)
{
	return value >= 0.0 ? 1.0 : -1.0;
}

vec3 Normal(uint vertex)
{
	uint packed = u_Frames.Words[vertex * 3u + 2u];
	vec2 value = max(
		vec2(float(bitfieldExtract(int(packed), 0, 16)), float(bitfieldExtract(int(packed), 16, 16))) / 32767.0,
		vec2(-1.0));
	vec3 normal = vec3(value, 1.0 - abs(value.x) - abs(value.y));
	if (normal.z < 0.0)
	{
		normal.x = (1.0 - abs(value.y)) * SignOf(value.x);
		normal.y = (1.0 - abs(value.x)) * SignOf(value.y);
	}
	return normalize(normal);
}

void main()
{
	if (gl_GlobalInvocationID.x >= u_Constants.Count)
	{
		return;
	}
	uint vertex = u_Constants.First + gl_GlobalInvocationID.x;
	uint from = u_Constants.FromVertex + vertex;
	uint to = u_Constants.ToVertex + vertex;
	float blend = u_Constants.FromMin.w;
	vec3 position = mix(
		Position(from, u_Constants.FromMin.xyz, u_Constants.FromExtent.xyz),
		Position(to, u_Constants.ToMin.xyz, u_Constants.ToExtent.xyz), blend);
	vec3 first = Normal(from);
	vec3 normal = mix(first, Normal(to), blend);
	float lengthSquared = dot(normal, normal);
	normal = lengthSquared > 1e-12 ? normal * inversesqrt(lengthSquared) : first;

	// The tangent turns as the normal does, by the shortest way from the mesh's own to the new one. Where the two are
	// opposite, that is a turn about the tangent itself.
	uint offset = vertex * AttributeStride;
	vec3 base = vec3(
		u_BaseAttributes.Values[offset], u_BaseAttributes.Values[offset + 1u], u_BaseAttributes.Values[offset + 2u]);
	vec3 tangent = vec3(
		u_BaseAttributes.Values[offset + 3u], u_BaseAttributes.Values[offset + 4u],
		u_BaseAttributes.Values[offset + 5u]);
	vec3 axis = cross(base, normal);
	float cosine = dot(base, normal);
	if (cosine > -0.999)
	{
		tangent = tangent * cosine + cross(axis, tangent) + axis * (dot(axis, tangent) / (1.0 + cosine));
	}

	for (uint i = 0u; i < 3u; ++i)
	{
		o_Positions.Values[vertex * 3u + i] = position[i];
		o_Attributes.Values[offset + i] = normal[i];
		o_Attributes.Values[offset + 3u + i] = tangent[i];
	}
}
