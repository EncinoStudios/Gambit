#ifndef GAMBIT_SHADOWS_GLSL
#define GAMBIT_SHADOWS_GLSL

// Sampling the shadow maps (D-059). The maps hold reversed depth: 1 nearest to the light, 0 where nothing casts, so a
// point is lit when its depth is at least what the map holds. Comparisons are made on gathered texels, which needs
// neither comparison samplers nor linear filtering of depth formats. Needs SceneData.glsl.

const uint ShadowFilterPcss = 1u;
const float GoldenAngle = 2.39996323;
// The steepest slope that the slope-scaled bias grows with.
const float MaxBiasSlope = 5.0;
// The furthest that a sample is lifted off a curved surface (LiftOffSurface), times its distance from the receiver.
const float MaxLift = 3.0;
// The widest filter of a cascade, as a share of the map (ShadowFilterCap): the margin the maps have around the view.
const float CascadeFilterCap = 1.0 / 32.0;

struct ShadowSlice
{
	mat4 WorldToShadow;
	vec4 Params; // cascades: x texel size, y depth range, z far view depth, w smallest difference of depth;
	             // local lights: x texel size per unit of distance, y distance of the nearest caster
};

layout(set = 2, binding = 0) uniform ShadowConstants
{
	vec4 SunDirection; // xyz: towards the sun
	vec4 Sun;          // x: cascades (0: none), y: filter, z: PCF radius, w: tan of half the sun's angle
	vec4 Range;        // x: the blend band, y: where shadows start fading, z: where they end
	vec4 Bias;         // x: constant, y: slope, z: normal, in texels
	uvec4 Samples;     // x: filter, y: blocker search
} u_Shadow;

layout(std430, set = 2, binding = 1) readonly buffer ShadowSliceBuffer
{
	ShadowSlice Slices[];
} u_Slices;

layout(set = 2, binding = 2) uniform texture2DArray u_CascadeMaps;
layout(set = 2, binding = 3) uniform texture2DArray u_LocalMaps;
layout(set = 2, binding = 4) uniform sampler u_ShadowSampler; // nearest, clamped

const uint MaxCascadeSlices = 4u; // the slices of local lights start here
// The widest filter and blocker search of a local light's map, as a share of the map's side.
const float LocalFilterCap = 1.0 / 16.0;

// A rotation per pixel without patterns that the eye picks up (interleaved gradient noise, Jimenez 2014). It does not
// change over time, so a picture is a function of the scene alone.
float InterleavedGradientNoise(vec2 pixel)
{
	return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// Point `index` of `count` of a disk of radius 1 (Vogel's spiral: every point stands for the same area).
vec2 VogelDisk(uint index, uint count, float rotation)
{
	float radius = sqrt((float(index) + 0.5) / float(count));
	float angle = float(index) * GoldenAngle + rotation;
	return radius * vec2(cos(angle), sin(angle));
}

// Two unit vectors perpendicular to `normal` and each other.
void Basis(vec3 normal, out vec3 tangent, out vec3 bitangent)
{
	vec3 other = abs(normal.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
	tangent = normalize(cross(other, normal));
	bitangent = cross(normal, tangent);
}

// How much of the bilinear footprint at `uv` lies at least as near the light as what the map holds there. Below the
// depths the map can hold (a filter's sample can lie there) only what it holds counts, not the empty texels.
float GatherLit(texture2DArray maps, vec2 uv, float layer, float reference)
{
	vec2 size = vec2(textureSize(sampler2DArray(maps, u_ShadowSampler), 0).xy);
	vec2 texel = uv * size - 0.5;
	vec2 base = floor(texel);
	vec2 f = texel - base;
	// Gathered at the corner the four texels share, so that the hardware picks exactly these.
	vec4 lit = vec4(lessThanEqual(
		textureGather(sampler2DArray(maps, u_ShadowSampler), vec3((base + 1.0) / size, layer), 0), vec4(max(reference, 0.0))));
	return mix(mix(lit.w, lit.z, f.x), mix(lit.x, lit.y, f.x), f.y);
}

// The point of a surface that a filter asks about. The filter reaches beyond the point's triangle, and where the mesh
// is hollow its neighbours stand above the plane of the triangle: a filter that only followed the plane would find them
// in the way and darken a smooth surface along the edges of its triangles.
struct Receiver
{
	vec3 Position;
	vec3 Normal;     // of the triangle, towards the viewer
	vec3 MeshNormal; // interpolated between the vertices, on the same side
	float Rise;      // how steeply neighbours may stand above the triangle's plane; 0 on flat and hard-edged surfaces
	float Curvature; // how much the mesh's normal turns per unit of distance
};

// The receiver of a pixel of a mesh; `meshNormal` is interpolated between the vertices. Takes derivatives.
Receiver MakeReceiver(vec3 position, vec3 faceNormal, vec3 meshNormal)
{
	Receiver receiver = Receiver(position, faceNormal, faceNormal, 0.0, 0.0);
	vec3 normal = normalize(meshNormal);
	vec3 turnX = dFdx(normal);
	vec3 turnY = dFdy(normal);
	vec3 stepX = dFdx(position);
	vec3 stepY = dFdy(position);
	// Half way between two triangles the mesh's normal is half way between theirs, so the other one is turned from
	// this one by twice the angle between the two. (False without a normal, which leaves the triangle's plane.)
	float cosine = dot(normal, faceNormal);
	if (abs(cosine) > 1e-3)
	{
		receiver.MeshNormal = cosine > 0.0 ? normal : -normal;
		receiver.Rise = 2.0 * sqrt(max(1.0 - cosine * cosine, 0.0)) / abs(cosine);
		receiver.Curvature = sqrt(dot(turnX, turnX) / max(dot(stepX, stepX), 1e-20)
			+ dot(turnY, turnY) / max(dot(stepY, stepY), 1e-20));
	}
	return receiver;
}

// How far towards the light a sample moves to be clear of the neighbouring triangles, which the maps do not tell from
// something in the way. `offset` is the sample's distance from the receiver across the light, `along` that on the
// receiver's plane.
float LiftOffSurface(Receiver receiver, float offset, float along, float NoL)
{
	float rise = along * (receiver.Rise + 0.5 * receiver.Curvature * along);
	return min(rise / max(NoL, 1e-3), MaxLift * offset);
}

// A point's place in a map: texture coordinates and depth.
vec3 ProjectShadow(mat4 worldToShadow, vec3 position)
{
	vec4 clip = worldToShadow * vec4(position, 1.0);
	vec3 ndc = clip.xyz / clip.w;
	return vec3(0.5 + 0.5 * ndc.x, 0.5 - 0.5 * ndc.y, ndc.z);
}

bool InsideMap(vec2 uv)
{
	return all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)));
}

// How far along the sun's direction the planes at the receiver go up per unit along the filter's two axes: that of the
// triangle and that of the mesh's normal. Of a plane that faces away from the sun, the other one's.
struct SunSlopes
{
	vec2 Triangle;
	vec2 Mesh;
};

SunSlopes FindSunSlopes(Receiver receiver, vec3 toSun, vec3 tangent, vec3 bitangent)
{
	float NoL = dot(receiver.Normal, toSun);
	float meshNoL = dot(receiver.MeshNormal, toSun);
	vec2 triangle = -vec2(dot(tangent, receiver.Normal), dot(bitangent, receiver.Normal)) / max(NoL, 1e-4);
	vec2 mesh = -vec2(dot(tangent, receiver.MeshNormal), dot(bitangent, receiver.MeshNormal)) / max(meshNoL, 1e-4);
	if (NoL <= 0.0)
	{
		triangle = meshNoL > 0.0 ? mesh : vec2(0.0);
	}
	if (meshNoL <= 0.0)
	{
		mesh = triangle;
	}
	return SunSlopes(triangle, mesh);
}

// How far towards the sun a filter's sample has to move to stay on the receiver's surface. It follows the plane of the
// triangle, but not down beyond that of the mesh's normal: a triangle that the sun only grazes ends before its plane
// leads far below the neighbours.
float SurfaceShift(Receiver receiver, SunSlopes slopes, vec2 disk, float NoL)
{
	float shift = max(dot(disk, slopes.Triangle), dot(disk, slopes.Mesh));
	float offset = length(disk);
	return shift + LiftOffSurface(receiver, offset, length(vec2(offset, shift)), NoL);
}

// The share of the sun that cascade `index` lets through to the receiver.
float SampleCascade(uint index, Receiver receiver, float rotation)
{
	ShadowSlice slice = u_Slices.Slices[index];
	float texel = slice.Params.x;
	float range = slice.Params.y;
	vec3 toSun = u_Shadow.SunDirection.xyz;
	float NoL = dot(receiver.Normal, toSun);
	float cosine = clamp(NoL, 0.0, 1.0);
	float sine = sqrt(1.0 - cosine * cosine);
	float slope = min(sine / max(cosine, 1e-3), MaxBiasSlope);
	vec3 origin = receiver.Position + receiver.Normal * (u_Shadow.Bias.z * texel * sine);
	float bias = texel * (u_Shadow.Bias.x + u_Shadow.Bias.y * slope) / range + slice.Params.w;

	vec3 tangent;
	vec3 bitangent;
	Basis(toSun, tangent, bitangent);
	SunSlopes slopes = FindSunSlopes(receiver, toSun, tangent, bitangent);
	float cap = CascadeFilterCap * float(textureSize(sampler2DArray(u_CascadeMaps, u_ShadowSampler), 0).x) * texel;
	float radius = min(u_Shadow.Sun.z, cap);
	float layer = float(index);

	// PCSS: the penumbra is as wide as the sun looks from the receiver across the distance to what blocks it.
	if (uint(u_Shadow.Sun.y) == ShadowFilterPcss)
	{
		float spread = u_Shadow.Sun.w;
		// Blockers as far as the top of the map can reach this far sideways.
		float above = max(1.0 - ProjectShadow(slice.WorldToShadow, origin).z, 0.0) * range;
		float search = clamp(spread * above, texel, cap);
		uint searches = u_Shadow.Samples.y;
		float distanceSum = 0.0;
		float blockers = 0.0;
		for (uint i = 0u; i < searches; ++i)
		{
			vec2 disk = VogelDisk(i, searches, rotation) * search;
			vec3 offset = tangent * disk.x + bitangent * disk.y;
			vec3 shift = offset + toSun * SurfaceShift(receiver, slopes, disk, NoL);
			vec3 at = ProjectShadow(slice.WorldToShadow, origin + shift);
			if (!InsideMap(at.xy))
			{
				continue;
			}
			float stored = textureLod(sampler2DArray(u_CascadeMaps, u_ShadowSampler), vec3(at.xy, layer), 0.0).r;
			if (stored > max(at.z + bias, 0.0))
			{
				distanceSum += (stored - at.z) * range;
				blockers += 1.0;
			}
		}
		if (blockers == 0.0)
		{
			return 1.0;
		}
		// Not sharper than the bilinear footprint of the map.
		radius = clamp(spread * distanceSum / blockers, 0.5 * texel, cap);
	}

	// What lies beside the map says nothing about the light.
	uint count = u_Shadow.Samples.x;
	float lit = 0.0;
	float taps = 0.0;
	for (uint i = 0u; i < count; ++i)
	{
		vec2 disk = VogelDisk(i, count, rotation) * radius;
		vec3 offset = tangent * disk.x + bitangent * disk.y;
		vec3 shift = offset + toSun * SurfaceShift(receiver, slopes, disk, NoL);
		vec3 at = ProjectShadow(slice.WorldToShadow, origin + shift);
		if (InsideMap(at.xy))
		{
			lit += GatherLit(u_CascadeMaps, at.xy, layer, at.z + bias);
			taps += 1.0;
		}
	}
	return taps > 0.0 ? lit / taps : 1.0;
}

// The cascade of a view depth; the number of cascades beyond the last one.
uint SelectCascade(float viewDepth)
{
	uint count = uint(u_Shadow.Sun.x);
	uint index = 0u;
	while (index < count && viewDepth > u_Slices.Slices[index].Params.z)
	{
		++index;
	}
	return index;
}

// How much of the next cascade takes over from cascade `index` at this view depth (0..1).
float CascadeBlendWeight(uint index, float viewDepth)
{
	if (index + 1u >= uint(u_Shadow.Sun.x))
	{
		return 0.0;
	}
	float end = u_Slices.Slices[index].Params.z;
	float start = index == 0u ? 0.0 : u_Slices.Slices[index - 1u].Params.z;
	float band = (end - start) * u_Shadow.Range.x;
	return band > 0.0 ? clamp((viewDepth - (end - band)) / band, 0.0, 1.0) : 0.0;
}

// The share of the sun that reaches the receiver (1 lit, 0 in shadow); `pixel` is the pixel being shaded.
float SunVisibility(Receiver receiver, vec2 pixel)
{
	float viewDepth = -(u_Frame.View * vec4(receiver.Position, 1.0)).z;
	uint index = SelectCascade(viewDepth);
	if (index >= uint(u_Shadow.Sun.x))
	{
		return 1.0;
	}
	float rotation = 2.0 * 3.14159265 * InterleavedGradientNoise(pixel);
	float visibility = SampleCascade(index, receiver, rotation);
	float blend = CascadeBlendWeight(index, viewDepth);
	if (blend > 0.0)
	{
		visibility = mix(visibility, SampleCascade(index + 1u, receiver, rotation), blend);
	}
	float fadeLength = max(u_Shadow.Range.z - u_Shadow.Range.y, 1e-4);
	return mix(visibility, 1.0, clamp((viewDepth - u_Shadow.Range.y) / fadeLength, 0.0, 1.0));
}

// The face of a point light's six maps that looks towards `direction`: +X, -X, +Y, -Y, +Z, -Z.
uint PointFace(vec3 direction)
{
	vec3 size = abs(direction);
	if (size.x >= size.y && size.x >= size.z)
	{
		return direction.x >= 0.0 ? 0u : 1u;
	}
	if (size.y >= size.z)
	{
		return direction.y >= 0.0 ? 2u : 3u;
	}
	return direction.z >= 0.0 ? 4u : 5u;
}

// One place of a local light's maps as `at` sees it: the slice, the texture coordinates and the receiver's depth.
struct LocalSample
{
	uint Slice;
	vec3 At;      // xy: texture coordinates, z: the depth to compare with (biased)
	float Along;  // distance from the light along the face's axis
	float Near;
};

LocalSample ProjectLocal(uint base, bool spot, vec3 lightPosition, vec3 position, float biasInTexels)
{
	LocalSample result;
	result.Slice = base + (spot ? 0u : PointFace(position - lightPosition));
	mat4 worldToShadow = u_Slices.Slices[result.Slice].WorldToShadow;
	vec4 clip = worldToShadow * vec4(position, 1.0);
	result.Along = clip.w;
	result.Near = clip.z; // the projection's depth row is (0, 0, 0, near)
	float bias = biasInTexels * u_Slices.Slices[result.Slice].Params.x * max(clip.w, 0.0);
	vec2 ndc = clip.xy / clip.w;
	// Depth is near / distance, so the bias moves the distance towards the light.
	result.At = vec3(0.5 + 0.5 * ndc.x, 0.5 - 0.5 * ndc.y, clip.z / max(clip.w - bias, clip.z));
	return result;
}

// Moves a sample of the filter along its ray from the light to the receiver's surface, so that it lies on the surface
// itself; `position` is the receiver's, moved off its surface by the normal bias. False when the ray misses the
// triangle's plane or meets it far behind the receiver: such a sample would compare the surface with itself at a place
// where it is seen at too flat an angle for the bias. That happens where the filter is wider than the light is high
// above the surface.
bool MoveToReceiver(vec3 lightPosition, Receiver receiver, vec3 position, inout vec3 point)
{
	float height = dot(lightPosition - position, receiver.Normal);
	float descent = dot(lightPosition - point, receiver.Normal);
	if (height <= 0.0 || descent < 0.5 * height)
	{
		return false;
	}
	float offset = distance(point, position);
	point = lightPosition + (point - lightPosition) * (height / descent);
	vec3 toLight = lightPosition - point;
	float far = length(toLight);
	float lift = LiftOffSurface(receiver, offset, distance(point, position), height / far);
	point += toLight * min(lift / far, 0.5);
	return true;
}

// The share of a point or spot light that reaches the receiver. `shadow` is the light's Shadow member.
float LocalVisibility(vec4 shadow, bool spot, vec3 lightPosition, Receiver receiver, vec2 pixel)
{
	vec3 position = receiver.Position;
	vec3 normal = receiver.Normal;
	uint base = uint(shadow.x);
	vec3 toLight = normalize(lightPosition - position);
	float cosine = clamp(dot(normal, toLight), 0.0, 1.0);
	float sine = sqrt(1.0 - cosine * cosine);
	float slope = min(sine / max(cosine, 1e-3), MaxBiasSlope);
	float biasInTexels = u_Shadow.Bias.x + u_Shadow.Bias.y * slope;

	LocalSample centre = ProjectLocal(base, spot, lightPosition, position, 0.0);
	if (centre.Along <= centre.Near)
	{
		return 1.0;
	}
	float texel = u_Slices.Slices[centre.Slice].Params.x * centre.Along;
	// Not past a light that hangs right above the surface, from where it would not be seen.
	float height = max(dot(lightPosition - position, normal), 0.0);
	vec3 origin = position + normal * min(u_Shadow.Bias.z * texel * sine, 0.5 * height);

	vec3 tangent;
	vec3 bitangent;
	Basis(toLight, tangent, bitangent);
	float cap = LocalFilterCap * float(textureSize(sampler2DArray(u_LocalMaps, u_ShadowSampler), 0).x) * texel;
	float radius = min(shadow.z, cap);
	float rotation = 2.0 * 3.14159265 * InterleavedGradientNoise(pixel);

	// PCSS: a source of radius shadow.w, a receiver at distance d and a blocker at b make a penumbra of radius
	// shadow.w * (d - b) / b at the receiver.
	if (uint(shadow.y) == ShadowFilterPcss)
	{
		// The nearest caster makes the widest penumbra. Half way at the most: around the light may be casters whose
		// distance is not known, and a search over all that they could shade would miss the thin ones.
		float nearest = min(u_Slices.Slices[centre.Slice].Params.y, 0.5 * centre.Along);
		float search = clamp(shadow.w * max(centre.Along - nearest, 0.0) / nearest, texel, cap);
		uint searches = u_Shadow.Samples.y;
		float distanceSum = 0.0;
		float blockers = 0.0;
		for (uint i = 0u; i < searches; ++i)
		{
			vec2 disk = VogelDisk(i, searches, rotation) * search;
			vec3 point = origin + tangent * disk.x + bitangent * disk.y;
			if (!MoveToReceiver(lightPosition, receiver, origin, point))
			{
				continue;
			}
			LocalSample tap = ProjectLocal(base, spot, lightPosition, point, biasInTexels);
			if (tap.Along <= tap.Near || !InsideMap(tap.At.xy))
			{
				continue;
			}
			float layer = float(tap.Slice - MaxCascadeSlices);
			float stored = textureLod(sampler2DArray(u_LocalMaps, u_ShadowSampler), vec3(tap.At.xy, layer), 0.0).r;
			if (stored > tap.At.z)
			{
				distanceSum += tap.Near / stored;
				blockers += 1.0;
			}
		}
		if (blockers == 0.0)
		{
			return 1.0;
		}
		float blocker = distanceSum / blockers;
		radius = clamp(shadow.w * (centre.Along - blocker) / blocker, 0.5 * texel, cap);
	}

	// A spot light's map ends at its cone: counting what lies beyond as lit would light the shadows at the cone's edge.
	uint count = u_Shadow.Samples.x;
	float lit = 0.0;
	float taps = 0.0;
	for (uint i = 0u; i < count; ++i)
	{
		vec2 disk = VogelDisk(i, count, rotation) * radius;
		vec3 point = origin + tangent * disk.x + bitangent * disk.y;
		if (!MoveToReceiver(lightPosition, receiver, origin, point))
		{
			continue;
		}
		LocalSample tap = ProjectLocal(base, spot, lightPosition, point, biasInTexels);
		if (tap.Along > tap.Near && InsideMap(tap.At.xy))
		{
			lit += GatherLit(u_LocalMaps, tap.At.xy, float(tap.Slice - MaxCascadeSlices), tap.At.z);
			taps += 1.0;
		}
	}
	return taps > 0.0 ? lit / taps : 1.0;
}

#endif
