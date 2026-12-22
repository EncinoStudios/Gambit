#version 460
#extension GL_GOOGLE_include_directive : require

// A camera's ClearColor behind the scene (D-068). It is a display color: written into the pre-exposed scene color
// divided by the exposure the output pass will apply, so it looks the same at every exposure. The blend state puts it
// behind what was drawn, by the coverage the scene color's alpha holds.

#include "Exposure.glsl"

layout(std430, set = 0, binding = 0) readonly buffer ExposureBuffer
{
	float EV100;
} u_Exposure;

layout(push_constant) uniform BackgroundConstants
{
	vec4 Color;
	float PreExposureEV100;
	float ExposureCompensation;
} u_Background;

layout(location = 0) out vec4 o_Color;

void main()
{
	float divisor = exp2(u_Exposure.EV100 - u_Background.PreExposureEV100 - u_Background.ExposureCompensation);
	o_Color = vec4(Sanitize(u_Background.Color.rgb * divisor), 1.0);
}
