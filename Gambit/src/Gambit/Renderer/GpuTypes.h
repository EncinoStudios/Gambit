#pragma once

#include "Gambit/Math/Math.h"

#include <cstdint>

// The C++ side of the data the scene shaders read (Gambit/Shaders/Include/SceneData.glsl), laid out as std140 (uniform
// blocks) and std430 (the light buffer) want it. Keep both in sync; the static_asserts check the sizes.

namespace Gambit::Gpu
{
	// Set 0, binding 0.
	struct FrameConstants
	{
		glm::mat4 View{ 1.0f };
		glm::mat4 Projection{ 1.0f };
		glm::mat4 ViewProjection{ 1.0f };
		glm::vec4 CameraPosition{ 0.0f };
		glm::mat4 SkyFromClip{ 1.0f };
		glm::vec4 Environment{ 0.0f }; // x: intensity times exposure, y: cos(rotation), z: sin, w: last level
		glm::vec4 Skybox{ 0.0f };      // x: level the skybox shows
		glm::vec4 Irradiance[9] = {};  // IrradianceSH9 of the environment
		float Exposure = 1.0f;
		float Time = 0.0f;
		uint32_t LightCount = 0;
		uint32_t Padding = 0;
		glm::mat4 WorldFromClip{ 1.0f };
		uint32_t DebugView = 0;
		uint32_t DebugEncodeSrgb = 0;
		uint32_t AmbientOcclusion = 0; // 1: the lighting set has the view's ambient occlusion
		uint32_t Padding2 = 0;
	};
	static_assert(sizeof(FrameConstants) == 544);

	enum class LightType : uint32_t
	{
		Directional = 0,
		Point = 1,
		Spot = 2
	};

	// Set 0, binding 1: an element of the light buffer.
	struct Light
	{
		glm::vec4 PositionType{ 0.0f };
		glm::vec4 DirectionRange{ 0.0f };
		glm::vec4 Color{ 0.0f };
		glm::vec4 Spot{ 0.0f };                      // x, y: the cone; z: how much of its shadow shows
		glm::vec4 Shadow{ -1.0f, 0.0f, 0.0f, 0.0f }; // x: its shadow maps (-1: none), y: filter, z, w: sizes
	};
	static_assert(sizeof(Light) == 80);

	// Push constants of every scene draw.
	struct DrawConstants
	{
		glm::mat4 Model{ 1.0f };
		glm::vec4 NormalMatrix[3] = { glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f),
			                          glm::vec4(0.0f, 0.0f, 1.0f, 0.0f) };
		uint32_t JointOffset = 0; // skinned draws: the first of their matrices in the joint palette
		uint32_t Padding[3] = {};
	};
	static_assert(sizeof(DrawConstants) == 128); // what every Vulkan device can push

	// Push constants of a shadow caster.
	struct ShadowDrawConstants
	{
		glm::mat4 ClipFromModel{ 1.0f };
		uint32_t JointOffset = 0;
	};
	static_assert(sizeof(ShadowDrawConstants) == 68);

	// Set 2, binding 0: the shadows of the view.
	struct ShadowConstants
	{
		glm::vec4 SunDirection{ 0.0f, 1.0f, 0.0f, 0.0f }; // xyz: towards the sun
		glm::vec4 Sun{ 0.0f };   // x: cascades (0: none), y: filter, z: PCF radius, w: tan of half the sun's angle
		glm::vec4 Range{ 0.0f }; // x: the blend band (of a cascade), y: where shadows start fading, z: where they end
		glm::vec4 Bias{ 0.0f };  // x: constant, y: slope, z: normal, in texels
		glm::uvec4 Samples{ 0 }; // x: filter, y: blocker search
	};
	static_assert(sizeof(ShadowConstants) == 80);

	// Set 2, binding 1: a map of the shadow maps; the sun's cascades first, then the local lights' maps.
	struct ShadowSlice
	{
		glm::mat4 WorldToShadow{ 1.0f };
		// Cascades: x texel size, y depth range, z far view depth, w the smallest difference of depth the map holds.
		// Local lights: x texel size per unit of distance, y the distance of the nearest caster along the face's axis.
		glm::vec4 Params{ 0.0f };
	};
	static_assert(sizeof(ShadowSlice) == 80);

	// Set 1, binding 0.
	struct MaterialConstants
	{
		glm::vec4 BaseColor{ 1.0f };
		glm::vec4 Emissive{ 0.0f };
		glm::vec4 UVTransform{ 1.0f, 1.0f, 0.0f, 0.0f };
		float Metallic = 0.0f;
		float Roughness = 0.5f;
		float NormalScale = 1.0f;
		float OcclusionStrength = 1.0f;
		float AlphaCutoff = 0.5f;
		uint32_t AlphaMode = 0;
		uint32_t Flags = 0; // MaterialFlag* bits
		uint32_t Padding = 0;
	};
	static_assert(sizeof(MaterialConstants) == 80);

	// MaterialConstants::Flags: the material has a normal map.
	inline constexpr uint32_t MaterialFlagNormalTexture = 1u;

	// Binding slots (D-031: unique per set across resource types).
	inline constexpr uint32_t FrameSet = 0;
	inline constexpr uint32_t MaterialSet = 1;
	inline constexpr uint32_t LightingSet = 2;
	inline constexpr uint32_t ShadowConstantsSlot = 0;
	inline constexpr uint32_t ShadowSlicesSlot = 1;
	inline constexpr uint32_t CascadeMapsSlot = 2;
	inline constexpr uint32_t LocalMapsSlot = 3;
	inline constexpr uint32_t ShadowSamplerSlot = 4;
	inline constexpr uint32_t OcclusionSlot = 5;
	inline constexpr uint32_t FrameConstantsSlot = 0;
	inline constexpr uint32_t LightsSlot = 1;
	inline constexpr uint32_t DrawConstantsSlot = 2;
	inline constexpr uint32_t EnvironmentCubeSlot = 3;
	inline constexpr uint32_t BrdfLutSlot = 4;
	inline constexpr uint32_t EnvironmentSamplerSlot = 5;
	inline constexpr uint32_t JointPaletteSlot = 6; // the joint matrices of skinned draws
	// The shadow pass's set 0 holds its push constants and the joint matrices.
	inline constexpr uint32_t ShadowDrawConstantsSlot = 0;
	inline constexpr uint32_t ShadowJointPaletteSlot = 1;
	inline constexpr uint32_t MaterialConstantsSlot = 0;
	// Texture n of a material (base color, metallic-roughness, normal, occlusion, emissive) is at 1 + 2n, its sampler
	// at 2 + 2n.
	inline constexpr uint32_t MaterialTextureCount = 5;
	[[nodiscard]] constexpr uint32_t MaterialTextureSlot(uint32_t index) noexcept
	{
		return 1 + 2 * index;
	}
	[[nodiscard]] constexpr uint32_t MaterialSamplerSlot(uint32_t index) noexcept
	{
		return 2 + 2 * index;
	}

	// Vertex streams: positions alone (depth-only passes read less), then the other attributes interleaved.
	struct VertexAttributes
	{
		glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
		glm::vec4 Tangent{ 1.0f, 0.0f, 0.0f, 1.0f };
		glm::vec2 UV0{ 0.0f };
		glm::vec2 UV1{ 0.0f };
		glm::vec4 Color{ 1.0f };
	};
	static_assert(sizeof(VertexAttributes) == 60);

	// What a morph target adds to one vertex it moves (Morph.comp.glsl, std430).
	struct MorphDelta
	{
		uint32_t Vertex = 0;
		glm::vec3 Position{ 0.0f };
		glm::vec3 Normal{ 0.0f };
		glm::vec3 Tangent{ 0.0f };
	};
	static_assert(sizeof(MorphDelta) == 40);

	// The push constants of Morph.comp.glsl: add `Count` deltas from `First` with `Weight`, or make the normals and
	// tangents of `Count` vertices from `First` unit length again.
	struct MorphConstants
	{
		uint32_t Normalize = 0;
		uint32_t First = 0;
		uint32_t Count = 0;
		float Weight = 0.0f;
	};

	// The push constants of VertexCache.comp.glsl: the bounds of the two frames (FromMin.w: how far towards the
	// second), where the frames start in the frame buffer and which vertices a dispatch writes.
	struct VertexCacheConstants
	{
		glm::vec4 FromMin{ 0.0f };
		glm::vec4 FromExtent{ 0.0f };
		glm::vec4 ToMin{ 0.0f };
		glm::vec4 ToExtent{ 0.0f };
		uint32_t FromVertex = 0;
		uint32_t ToVertex = 0;
		uint32_t First = 0;
		uint32_t Count = 0;
	};

	// The third stream of skinned meshes.
	struct SkinVertex
	{
		glm::u16vec4 Joints{ 0 };
		glm::vec4 Weights{ 0.0f };
	};
	static_assert(sizeof(SkinVertex) == 24);

	// Vertex of the debug line pass.
	struct LineVertex
	{
		glm::vec3 Position{ 0.0f };
		glm::vec4 Color{ 1.0f };
	};
	static_assert(sizeof(LineVertex) == 28);
}
