#ifndef GAMBIT_NORMALS_GLSL
#define GAMBIT_NORMALS_GLSL

// Unit vectors in two numbers (octahedral encoding), for the view's normal target.

vec2 EncodeNormal(vec3 n)
{
	vec2 p = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
	if (n.z < 0.0)
	{
		p = (1.0 - abs(p.yx)) * vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
	}
	return p;
}

vec3 DecodeNormal(vec2 p)
{
	vec3 n = vec3(p, 1.0 - abs(p.x) - abs(p.y));
	float t = max(-n.z, 0.0);
	n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
	return normalize(n);
}

#endif
