#version 460
#extension GL_GOOGLE_include_directive : require

// The forward pass's vertex shader for skinned meshes.

#define GB_SKINNED
#include "PBRVertex.glsl"
