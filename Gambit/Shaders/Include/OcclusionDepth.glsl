#ifndef GAMBIT_OCCLUSION_DEPTH_GLSL
#define GAMBIT_OCCLUSION_DEPTH_GLSL

// The depth beside the visibility in the ambient occlusion targets, by which the filters tell surfaces apart: in world
// units, 0 where there is no surface. The view depth of a perspective view. In an orthographic view distance from the
// camera means nothing (the camera may even be in front of what it sees): one more than the distance to the near plane.
float OcclusionDepth(mat4 viewFromClip, float viewZ)
{
	const float LargestHalf = 65504.0;
	bool perspective = viewFromClip[2][3] != 0.0;
	float nearZ = viewFromClip[2].z + viewFromClip[3].z; // of depth 1, orthographic
	return min(perspective ? -viewZ : 1.0 + max(nearZ - viewZ, 0.0), LargestHalf);
}

// The difference of depth at which the filters take two places for different surfaces: `tolerance` is a share of the
// depth, in an orthographic view of the height it shows (`viewHeight` world units, 0 for perspective views).
float OcclusionDepthSpread(float depth, float tolerance, float viewHeight)
{
	// Half floats step by up to depth / 1024: within a few steps a tilted surface looks like stairs.
	return viewHeight > 0.0 ? max(tolerance * viewHeight, depth / 256.0) : tolerance * depth;
}

#endif
