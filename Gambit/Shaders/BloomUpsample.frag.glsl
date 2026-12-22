#version 460

// One upsample of the bloom chain: the average of this level's downsample and of the smaller levels, which the next
// smaller one (blurred by a 3 x 3 tent) holds the average of. Averages stay within what a half float holds.

layout(set = 0, binding = 0) uniform texture2D u_Smaller;
layout(set = 0, binding = 1) uniform sampler u_Sampler; // linear, clamped
layout(set = 0, binding = 2) uniform texture2D u_Level;

layout(push_constant) uniform UpsampleConstants
{
	float LevelShare; // of this level in the average
} u_Constants;

layout(location = 0) in vec2 v_UV;

layout(location = 0) out vec4 o_Color;

void main()
{
	vec2 texel = 1.0 / vec2(textureSize(sampler2D(u_Smaller, u_Sampler), 0));
	vec3 sum = vec3(0.0);
	for (int y = -1; y <= 1; ++y)
	{
		for (int x = -1; x <= 1; ++x)
		{
			float weight = float((2 - abs(x)) * (2 - abs(y))) / 16.0;
			sum += weight * textureLod(sampler2D(u_Smaller, u_Sampler), v_UV + vec2(x, y) * texel, 0.0).rgb;
		}
	}
	vec3 level = textureLod(sampler2D(u_Level, u_Sampler), v_UV, 0.0).rgb;
	o_Color = vec4(mix(sum, level, u_Constants.LevelShare), 1.0);
}
