#ifndef GAMBIT_CUBE_MAP_GLSL
#define GAMBIT_CUBE_MAP_GLSL

// Cubemap faces and equirectangular images (D-048). The C++ counterparts are in Renderer/EnvironmentMap.h.

const float EnvironmentPi = 3.14159265358979;

// The direction through the point `st` in [-1, 1]^2 of a cube face (s right, t down in the face's image), in Vulkan's
// face order +X, -X, +Y, -Y, +Z, -Z. Not normalized.
vec3 CubeDirection(uint face, vec2 st)
{
	switch (face)
	{
		case 0u: return vec3(1.0, -st.y, -st.x);
		case 1u: return vec3(-1.0, -st.y, st.x);
		case 2u: return vec3(st.x, 1.0, st.y);
		case 3u: return vec3(st.x, -1.0, -st.y);
		case 4u: return vec3(st.x, -st.y, 1.0);
		default: return vec3(-st.x, -st.y, -1.0);
	}
}

// u = 0.5 looks along -Z and grows to the right, v = 0 is straight up.
vec2 EquirectFromDirection(vec3 direction)
{
	vec3 d = normalize(direction);
	// atan(0, 0) is undefined at the poles; any longitude will do there.
	float longitude = abs(d.x) + abs(d.z) > 0.0 ? atan(d.x, -d.z) : 0.0;
	return vec2(longitude / (2.0 * EnvironmentPi) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / EnvironmentPi);
}

#endif
