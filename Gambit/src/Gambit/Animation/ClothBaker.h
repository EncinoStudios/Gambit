#pragma once

#include "Gambit/Core/Result.h"
#include "Gambit/Renderer/MeshSource.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace Gambit
{
	inline constexpr uint32_t MaxClothFrames = 10000;
	// Particles times frames of one bake, which bounds its memory.
	inline constexpr uint64_t MaxClothSamples = 1u << 23;
	// Vertices times simulation steps of one bake, warmup included, which bounds its time: some twenty minutes.
	inline constexpr uint64_t MaxClothSteps = 1u << 31;
	inline constexpr uint32_t MaxClothSubsteps = 100;
	inline constexpr float MaxClothWarmup = 60.0f;

	enum class ClothColliderShape : uint8_t
	{
		Plane, // the half space below the local XZ plane
		Sphere,
		Capsule, // around the local Y axis
		Box
	};

	struct ClothColliderKey
	{
		float Time = 0.0f; // seconds from the first frame
		glm::vec3 Position{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
	};

	// Something the cloth lies on or is pushed by, in the space of the mesh.
	struct ClothCollider
	{
		ClothColliderShape Shape = ClothColliderShape::Sphere;
		glm::vec3 Position{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		float Radius = 0.5f;
		float Height = 1.0f; // of a capsule: between the centres of its caps
		glm::vec3 HalfExtents{ 0.5f };
		// Where it is over time, instead of Position and Rotation: ascending times, between which it moves linearly.
		std::vector<ClothColliderKey> Keys;
	};

	struct ClothPinBox
	{
		glm::vec3 Min{ 0.0f };
		glm::vec3 Max{ 0.0f };
	};

	struct ClothPinColor
	{
		glm::vec3 Color{ 1.0f, 0.0f, 0.0f }; // linear, as the vertex colours of the mesh
		float Tolerance = 0.1f;              // the largest difference of a channel
	};

	struct ClothSettings
	{
		uint32_t Frames = 60;
		float FrameRate = 30.0f;
		uint32_t Substeps = 20;     // simulation steps per frame
		float Stiffness = 1.0f;     // 0..1: how much of its stretch a step takes back
		float BendStiffness = 0.2f; // 0..1: how much of a bend a frame takes back
		float MaxStretch = 0.05f;   // the share by which an edge may get longer
		float Damping = 0.5f;       // of the velocity, per second
		glm::vec3 Gravity{ 0.0f, -9.81f, 0.0f };
		glm::vec3 Wind{ 0.0f };  // the velocity of the air
		float Gust = 0.0f;       // 0..1: how much the wind varies
		float Drag = 2.0f;       // how fast the air takes the cloth along, per second
		uint64_t Seed = 0;       // of the gusts
		float Thickness = 0.01f; // the distance kept from colliders
		float Friction = 0.3f;   // 0..1: against colliders
		float Warmup = 2.0f;     // seconds simulated before the first frame
		bool Loop = true;
		std::optional<uint32_t> BlendFrames; // of a loop; default: a quarter of the frames

		// A vertex is pinned (stays where the mesh has it) when any of these holds.
		std::optional<float> PinAbove; // its height (y) is at least this
		std::vector<ClothPinBox> PinBoxes;
		std::optional<ClothPinColor> PinColor;

		std::vector<ClothCollider> Colliders;
	};

	struct ClothBake
	{
		uint32_t VertexCount = 0; // the source vertices of the mesh (MeshData::GetSourceVertexCount)
		uint32_t ParticleCount = 0;
		uint32_t PinnedCount = 0;
		std::vector<glm::vec3> Positions; // frame after frame, VertexCount each
		std::vector<glm::vec3> Normals;
		float LargestStretch = 0.0f; // the largest share by which an edge is longer than in the mesh, in any frame
	};

	// Told how far a bake is (0..1); returning false stops it.
	using ClothProgress = std::function<bool(float fraction)>;

	// Checks what does not depend on a mesh; the error names the setting.
	[[nodiscard]] Result<void> ValidateClothSettings(const ClothSettings& settings);

	// Simulates `mesh` as cloth (D-141): vertices at one position move as one, edges keep their length, and the frames
	// are in the order of the mesh's source vertices, as a vertex cache has them. The same mesh and settings give the
	// same result on every machine. Nothing when `progress` stopped it. The cloth does not collide with itself.
	[[nodiscard]] Result<std::optional<ClothBake>>
	BakeCloth(const MeshData& mesh, const ClothSettings& settings, const ClothProgress& progress = {});
}
