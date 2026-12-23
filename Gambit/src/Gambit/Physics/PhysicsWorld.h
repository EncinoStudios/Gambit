#pragma once

#include "Gambit/Core/Base.h"
#include "Gambit/Core/UUID.h"
#include "Gambit/ECS/WorldResource.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Physics/PhysicsSettings.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Gambit
{
	class AssetManager;
	class DebugDrawList;
	class World;

	// What a host gives the physics of a simulation world.
	struct PhysicsSetup
	{
		PhysicsSettings Settings;       // of the project, valid (ValidatePhysicsSettings)
		AssetManager* Assets = nullptr; // where mesh and hull colliders load from; must outlive the world
		// Threads that help the simulation; negative: as many as suit the machine. Never changes a result (D-101).
		int32_t WorkerThreads = -1;
	};

	// Forces and impulses that systems ask for. The PhysicsSystem applies their sum to the dynamic bodies of its next
	// step; a force acts for that one step. Values that are not finite are refused; any other is fine, because what is
	// limited is the speed that comes of it (D-111).
	class PhysicsCommands
	{
	public:
		static constexpr size_t MaxCommands = 100'000;

		enum class Kind : uint8_t
		{
			Force,   // newtons
			Impulse, // newton seconds
			Torque,  // newton metres
			AngularImpulse
		};

		struct Command
		{
			Kind Type = Kind::Force;
			UUID Entity;
			glm::vec3 Value{ 0.0f };
			std::optional<glm::vec3> Point; // world space; the centre of mass without one
		};

		// False when the queue is full, a value is not finite or a point is out of the world.
		bool AddForce(UUID entity, const glm::vec3& force, std::optional<glm::vec3> point = std::nullopt);
		bool AddImpulse(UUID entity, const glm::vec3& impulse, std::optional<glm::vec3> point = std::nullopt);
		bool AddTorque(UUID entity, const glm::vec3& torque);
		bool AddAngularImpulse(UUID entity, const glm::vec3& impulse);

		[[nodiscard]] const std::vector<Command>& GetPending() const noexcept { return m_Commands; }
		void Clear() noexcept { m_Commands.clear(); }

	private:
		bool Add(Kind kind, UUID entity, const glm::vec3& value, std::optional<glm::vec3> point);

		std::vector<Command> m_Commands;
	};

	// Which bodies a query sees.
	struct QueryFilter
	{
		uint32_t LayerMask = ~0u; // bit i: the i-th layer of Physics.Layers
		bool IncludeSensors = false;
		UUID Ignore; // one entity's body that is not seen
	};

	struct RayHit
	{
		UUID Entity;
		glm::vec3 Point{ 0.0f };
		glm::vec3 Normal{ 0.0f }; // of the surface; against the direction when the query starts inside
		float Distance = 0.0f;
		float Fraction = 0.0f; // Distance / the query's maximum
	};

	// The volume of a shape cast or overlap.
	struct QueryShape
	{
		enum class Type : uint8_t
		{
			Sphere,
			Box,
			Capsule
		};

		Type Kind = Type::Sphere;
		float Radius = 0.5f;           // sphere and capsule
		float HalfHeight = 0.5f;       // capsule: half the straight part, along its Y axis
		glm::vec3 HalfExtents{ 0.5f }; // box
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
	};

	// The physics of one World (D-040, D-101): the Jolt system, the bodies, joints and characters that stand for the
	// components, and what the simulation remembers between ticks. A world resource: World::Copy copies it, so the copy
	// continues bit-identically. Made by AttachPhysics; the PhysicsSystem drives it.
	//
	// Queries see the bodies as the last Physics phase left them (D-103) and are deterministic: hits are sorted by
	// distance, then UUID. Queries with values that are not finite or make no sense find nothing.
	class PhysicsWorld final : public IWorldResource
	{
	public:
		static constexpr float MaxQueryDistance = 1.0e6f;

		explicit PhysicsWorld(const PhysicsSetup& setup);
		~PhysicsWorld() override;
		PhysicsWorld(const PhysicsWorld&) = delete;
		PhysicsWorld& operator=(const PhysicsWorld&) = delete;

		// The physics of `world`; nullptr without one.
		[[nodiscard]] static PhysicsWorld* Find(const World& world) noexcept;
		// How often an assertion of Jolt has failed in this process (Debug builds log them and go on): a bug in the
		// engine, never in content. The test executable fails when it is not 0.
		[[nodiscard]] static uint32_t GetAssertCount() noexcept;

		// Creates, changes and removes bodies, characters and joints to match the components.
		void Sync(World& world);
		// Whether Sync or Step has made the bodies of the components. Those of a copied world stand as they are.
		[[nodiscard]] bool IsSynced() const noexcept;
		// One tick of `deltaTime` seconds: Sync, the queued commands, the characters, one step of Jolt, then the
		// results are written to the components and the events emitted.
		void Step(World& world, float deltaTime);

		[[nodiscard]] Scope<IWorldResource> Clone() const override;
		void Reset() override;

		[[nodiscard]] PhysicsCommands& GetCommands() noexcept;
		[[nodiscard]] const PhysicsSettings& GetSettings() const noexcept;

		[[nodiscard]] glm::vec3 GetGravity() const noexcept;
		// Wakes every body. Refused (false) for a value that is not finite or beyond the settings' range.
		bool SetGravity(const glm::vec3& gravity);

		// The index of a layer of Physics.Layers.
		[[nodiscard]] std::optional<uint32_t> FindLayer(std::string_view name) const noexcept;

		[[nodiscard]] std::optional<RayHit> Raycast(
			const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
			const QueryFilter& filter = {}) const;
		// Every hit, a body once per sub-shape that the ray enters.
		[[nodiscard]] std::vector<RayHit> RaycastAll(
			const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
			const QueryFilter& filter = {}) const;
		// The first body a shape hits when it moves from `origin` along `direction`.
		[[nodiscard]] std::optional<RayHit> ShapeCast(
			const QueryShape& shape, const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
			const QueryFilter& filter = {}) const;
		// The entities whose bodies touch the shape at `position`, by UUID.
		[[nodiscard]] std::vector<UUID>
		Overlap(const QueryShape& shape, const glm::vec3& position, const QueryFilter& filter = {}) const;

		// The outlines of every collider, for debugging.
		void DrawColliders(DebugDrawList& list, float duration = 0.0f) const;

		[[nodiscard]] size_t GetBodyCount() const noexcept;
		[[nodiscard]] size_t GetJointCount() const noexcept;
		[[nodiscard]] size_t GetCharacterCount() const noexcept;
		// Whether the entity's body is awake; false without one.
		[[nodiscard]] bool IsAwake(UUID entity) const;
		// What could not be simulated and why, each problem of an entity once (also logged); the first 100.
		[[nodiscard]] std::span<const std::string> GetProblems() const noexcept override;

		struct Impl;

	private:
		Scope<Impl> m_Impl;
	};
}
