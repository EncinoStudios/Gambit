#version 460
#extension GL_GOOGLE_include_directive : require

// The depth prepass of skinned meshes.

#define GB_SKINNED
#include "DepthPrepassVertex.glsl"
