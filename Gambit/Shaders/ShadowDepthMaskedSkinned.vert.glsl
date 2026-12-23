#version 460
#extension GL_GOOGLE_include_directive : require

// Skinned alpha-masked shadow casters.

#define GB_MASKED
#define GB_SKINNED
#include "ShadowVertex.glsl"
