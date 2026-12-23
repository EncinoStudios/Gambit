#ifndef GAMBIT_SCENE_DATA_GLSL
#define GAMBIT_SCENE_DATA_GLSL

// The data every scene pass shares (SceneRenderer): set 0 holds the view's constants and lights, push constants the
// draw (materials: MaterialData.glsl; shadows: Shadows.glsl). The C++ mirrors are in Renderer/GpuTypes.h; keep both in sync.

const uint LightTypeDirectional = 0u;
const uint LightTypePoint = 1u;
const uint LightTypeSpot = 2u;

layout(set = 0, binding = 0) uniform FrameConstants
{
	mat4 View;
	mat4 Projection;
	mat4 ViewProjection;
	vec4 CameraPosition;  // xyz: world position of the eye
	mat4 SkyFromClip;     // clip space to directions from the eye
	vec4 Environment;     // x: luminance of an environment value of 1, pre-exposed; y, z: cos, sin of its yaw;
	                      // w: the prefiltered cubemap's last level
	vec4 Skybox;          // x: the level the skybox shows
	vec4 Irradiance[9];   // the environment's irradiance / pi as spherical harmonics (EnvironmentMap.h)
	float Exposure;       // multiplies every luminance: 1 / (1.2 * 2^EV100)
	float Time;           // seconds of simulated time
	uint LightCount;
	uint FramePadding;
	mat4 WorldFromClip;   // the inverse of ViewProjection
	uint DebugView;       // RenderDebugView
	uint DebugEncodeSrgb; // the debug view's target is UNORM
	uint AmbientOcclusion; // 1: u_Occlusion holds the view's ambient occlusion
	uint FramePadding2;
} u_Frame;

// One punctual light. Colors carry the intensity in physical units, pre-exposed: lux for directional lights, candela
// for point and spot lights.
struct GpuLight
{
	vec4 PositionType;   // xyz: world position (point, spot); w: light type
	vec4 DirectionRange; // xyz: unit direction the light travels (directional, spot); w: range (0: unlimited)
	vec4 Color;          // rgb: color times intensity times exposure
	vec4 Spot;           // x: cos(outer angle), y: 1 / max(cos(inner) - cos(outer), 1e-4), z: how much of its shadow shows
	vec4 Shadow;         // x: its shadow maps (-1: none), y: filter, z: PCF radius, w: source size (Shadows.glsl)
};

layout(std430, set = 0, binding = 1) readonly buffer LightBuffer
{
	GpuLight Lights[];
} u_Lights;

layout(set = 0, binding = 3) uniform textureCube u_EnvironmentCube; // prefiltered, level = roughness
layout(set = 0, binding = 4) uniform texture2D u_BrdfLut;
layout(set = 0, binding = 5) uniform sampler u_EnvironmentSampler;

// A world direction in the environment's own frame (turned back by its yaw).
vec3 ToEnvironment(vec3 direction)
{
	float c = u_Frame.Environment.y;
	float s = u_Frame.Environment.z;
	return vec3(c * direction.x - s * direction.z, direction.y, s * direction.x + c * direction.z);
}

layout(push_constant) uniform DrawConstants
{
	mat4 Model;
	// The inverse transpose of the model's 3x3 part, by columns; NormalMatrix[0].w is the sign of the model's
	// determinant (-1 for mirrored transforms, which flip the bitangent), NormalMatrix[1].w is 1 when the draw
	// receives shadows, NormalMatrix[2].w is 1 when ambient occlusion applies (not to blended surfaces, which the
	// depth prepass does not hold).
	vec4 NormalMatrix[3];
	uint JointOffset; // skinned draws: where their joint matrices start (Skinning.glsl)
	uint DrawPadding0;
	uint DrawPadding1;
	uint DrawPadding2;
} u_Draw;

mat3 GetNormalMatrix()
{
	return mat3(u_Draw.NormalMatrix[0].xyz, u_Draw.NormalMatrix[1].xyz, u_Draw.NormalMatrix[2].xyz);
}

#endif
