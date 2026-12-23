#pragma once

// Jolt.h comes before every other Jolt header.
#include <Jolt/Jolt.h>

// The inside of PhysicsWorld, shared by its translation units (Internal/*.cpp).
//
// Records remember what was last applied to Jolt and what was last written to the components: a component that
// differs was changed by gameplay (D-100). They are plain values except for the Jolt references, and Clone rebuilds
// those from them.

#include "Gambit/Core/UUID.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Physics/Components/PhysicsComponents.h"
#include "Gambit/Physics/Internal/BodySources.h"
#include "Gambit/Physics/Internal/ExactBroadPhase.h"
#include "Gambit/Physics/Internal/IndexAllocator.h"
#include "Gambit/Physics/Internal/JointedPairs.h"
#include "Gambit/Physics/Internal/JoltRuntime.h"
#include "Gambit/Physics/Internal/Layers.h"
#include "Gambit/Physics/PhysicsEvents.h"
#include "Gambit/Physics/PhysicsWorld.h"

#include <Jolt/Core/JobSystem.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Gambit
{
	class AssetManager;
	class Entity;
	class World;

	inline constexpr uint32_t NoLayer = ~0u;

	// Positions beyond this are refused: floats have no precision left for a simulation out there.
	inline constexpr float MaxCoordinate = 1.0e6f;

	// Finite and within MaxCoordinate.
	[[nodiscard]] bool IsUsablePosition(const glm::vec3& value);
	[[nodiscard]] bool IsFinite(const glm::vec3& value);

	// Everything about a body except its pose, velocities and shape.
	struct BodyParams
	{
		BodyType Type = BodyType::Static;
		MotionQuality Quality = MotionQuality::Discrete;
		float Mass = 0.0f;
		float LinearDamping = 0.05f;
		float AngularDamping = 0.05f;
		float GravityFactor = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;
		bool IsSensor = false;
		bool AllowSleeping = true;
		uint8_t AllowedDofs = 0x3f;
		uint32_t Layer = 0;

		[[nodiscard]] bool operator==(const BodyParams&) const = default;
	};

	struct BodyRecord
	{
		JPH::BodyID Id;
		BodyParams Params;
		JPH::ShapeRefC Shape;
		uint64_t ShapeHash = 0;
		Pose Components;                  // the entity's world pose as last applied or written
		Pose Body;                        // the Jolt body's pose as last written back
		glm::vec3 LinearVelocity{ 0.0f }; // as last applied or written
		glm::vec3 AngularVelocity{ 0.0f };
		// A kinematic body moved by its Transform shows the velocity of that move for one tick; then the authored one
		// returns.
		bool Driven = false;
		glm::vec3 AuthoredLinearVelocity{ 0.0f };
		glm::vec3 AuthoredAngularVelocity{ 0.0f };
	};

	struct CharacterParams
	{
		float Height = 1.8f;
		float Radius = 0.3f;
		float MaxSlopeDeg = 45.0f;
		float StepHeight = 0.3f;
		float Mass = 70.0f;
		float MaxStrength = 100.0f;
		uint32_t Layer = 0;

		[[nodiscard]] bool operator==(const CharacterParams&) const = default;
	};

	struct CharacterRecord
	{
		JPH::Ref<JPH::CharacterVirtual> Character;
		CharacterParams Params;
		uint32_t CharacterIndex = 0; // in CharacterIds
		JPH::BodyID InnerBody;
		glm::vec3 Position{ 0.0f }; // of the entity, as last applied or written
		bool Stepped = false;
	};

	enum class JointKind : uint8_t
	{
		Fixed,
		Hinge,
		Distance
	};

	// What makes a joint anew when it changes.
	struct JointFrame
	{
		UUID Connected;     // the component's ConnectedEntity
		UUID Body;          // the entity whose body the joint holds: its own or the nearest above it (D-112)
		UUID ConnectedBody; // the same for ConnectedEntity; null for the world
		glm::vec3 Anchor{ 0.0f };
		glm::vec3 ConnectedAnchor{ 0.0f };
		glm::vec3 Axis{ 0.0f, 1.0f, 0.0f };

		[[nodiscard]] bool operator==(const JointFrame&) const = default;
	};

	// What a joint takes on in place.
	struct JointParams
	{
		float Min = 0.0f; // hinge angle (radians) or distance
		float Max = 0.0f;
		bool Limited = false;
		bool Motor = false;
		float MotorSpeed = 0.0f; // radians per second
		float MaxMotorTorque = 0.0f;
		float BreakForce = 0.0f;
		float BreakTorque = 0.0f;
		bool CollideConnected = false;

		[[nodiscard]] bool operator==(const JointParams&) const = default;
	};

	// An entity has at most one joint of each kind.
	struct JointKey
	{
		UUID Entity;
		JointKind Kind = JointKind::Fixed;

		[[nodiscard]] auto operator<=>(const JointKey&) const = default;
	};

	struct JointRecord
	{
		JointKey Key;
		JointFrame Frame;
		JointParams Params;
		JPH::Ref<JPH::TwoBodyConstraintSettings> Settings; // in the local space of the bodies: rebuilds it anywhere
		JPH::Ref<JPH::TwoBodyConstraint> Constraint;
		uint32_t Index = 0; // in ConstraintIds, also the solver priority
		float InitialDistance = 0.0f;
		bool HoldsPair = false; // whether it is counted in Impl::Jointed
		// The highest impulses of the collision steps of this tick but the last, of a joint that can break.
		float PeakForceImpulse = 0.0f;
		float PeakTorqueImpulse = 0.0f;
	};

	// An entity pair that touches.
	using PairKey = std::pair<UUID, UUID>;

	struct TouchState
	{
		UUID Sensor; // the sensor of a trigger pair; null for a collision
	};

	// One contact manifold, as the listener saw it.
	struct ContactRecord
	{
		uint64_t A = 0; // entity UUIDs, A < B
		uint64_t B = 0;
		uint32_t SubShapeA = 0;
		uint32_t SubShapeB = 0;
		float Depth = 0.0f;
		glm::vec3 Point{ 0.0f };
		glm::vec3 Normal{ 0.0f }; // from A to B
		float Impulse = 0.0f;
		uint64_t Sensor = 0; // the sensor's UUID
	};

	// Runs on the job threads: only records, the system sorts after the step (D-102).
	class ContactCollector final : public JPH::ContactListener
	{
	public:
		void OnContactAdded(
			const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold,
			JPH::ContactSettings& settings) override
		{
			Record(body1, body2, manifold, settings);
		}
		void OnContactPersisted(
			const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold,
			JPH::ContactSettings& settings) override
		{
			Record(body1, body2, manifold, settings);
		}

		[[nodiscard]] std::vector<ContactRecord> Take();

	private:
		void Record(
			const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold,
			const JPH::ContactSettings& settings);

		std::mutex m_Mutex;
		std::vector<ContactRecord> m_Records;
	};

	struct PhysicsWorld::Impl
	{
		explicit Impl(const PhysicsSetup& setup);
		~Impl();
		Impl(const Impl&) = delete;
		Impl& operator=(const Impl&) = delete;

		// PhysicsWorld.cpp
		void EnsureSystem();
		void Report(Gambit::World& world, UUID entity, const std::string& problem);
		[[nodiscard]] JPH::BodyInterface& Bodies_() { return System->GetBodyInterface(); }
		// Makes Jolt's world what the components say; false when neither holds anything. Without a time to move in
		// (0), kinematic bodies are placed.
		bool SyncAll(Gambit::World& world, float deltaTime);
		void CopyFrom(const Impl& source);
		void Clear();

		// Internal/Bodies.cpp
		// Makes the bodies what the components say, as far as those changed.
		void SyncBodies(Gambit::World& world, bool rebuilt, float deltaTime);
		void SyncBody(Gambit::World& world, size_t source, float deltaTime);
		// Makes the Jolt body of a record, with the record's own id when it has one. AddNewBodies puts it, and all
		// others that were made since, into the world.
		void MakeBody(
			UUID entity, BodyRecord& record, const Pose& pose, const glm::vec3& linearVelocity,
			const glm::vec3& angularVelocity);
		void ApplyParams(const BodyRecord& record);
		[[nodiscard]] std::optional<uint32_t> FindLayerIndex(std::string_view name) const;
		void RemoveBody(UUID entity);
		void ApplyCommands(float deltaTime);
		// Writes the results of the bodies of these entities, which were awake before or after the step.
		void WriteBackBodies(Gambit::World& world, const std::vector<UUID>& moved);
		void WriteBackBody(Gambit::World& world, size_t source, BodyRecord& record);
		[[nodiscard]] JPH::BodyID AllocateBodyId();
		void ReleaseBodyId(JPH::BodyID id);
		void AddNewBodies();
		// Wakes what is near the body, here and now or (FlushWakes) once the new bodies are there.
		void WakeAround(const JPH::BodyID& id);
		void FlushWakes();
		void CollectActive(std::vector<UUID>& active) const;
		// The body of an entity: a rigid body or a character's inner body. Invalid without one.
		[[nodiscard]] JPH::BodyID FindBody(UUID entity) const;

		// Internal/Characters.cpp
		void SyncCharacters(Gambit::World& world);
		void RemoveCharacter(UUID entity);
		void MakeCharacter(UUID entity, CharacterRecord& record, const glm::vec3& position);
		void UpdateCharacters(Gambit::World& world, float deltaTime);

		// Internal/Joints.cpp
		void SyncJoints(Gambit::World& world);
		// The entity whose body `entity` belongs to: itself or the nearest one above it. Null without one.
		[[nodiscard]] UUID FindBodyEntity(Gambit::World& world, UUID entity) const;
		void RemoveJointsOf(UUID entity);
		void RemoveJoint(size_t index);
		// Makes the joint or reports why it cannot be made.
		void MakeJoint(Gambit::World& world, const JointKey& key, const JointFrame& frame, const JointParams& params);
		void AddJoint(JointRecord record, JPH::Body& first, JPH::Body& second);
		void ApplyJointParams(JointRecord& record);
		// Whether the two bodies of the joint pass through each other because of it.
		void HoldPair(JointRecord& record, bool hold);
		// Runs Jolt's update; what the joints bear in each of its collision steps counts for BreakJoints.
		[[nodiscard]] JPH::EPhysicsUpdateError UpdateSystem(float deltaTime, int steps);
		void BreakJoints(Gambit::World& world, float subStep);

		// Internal/Contacts.cpp
		void EmitContacts(Gambit::World& world);

		Ref<JoltRuntime> Runtime; // first: outlives everything Jolt
		PhysicsSetup Setup;
		CollisionMatrix Matrix;
		BroadPhaseLayers BroadPhase;
		ObjectVsBroadPhaseFilter ObjectVsBroadPhase;
		LayerPairFilter PairFilter;
		ContactCollector Listener;
		Scope<JPH::TempAllocator> Allocator;
		Scope<JPH::JobSystem> Jobs;
		Scope<JPH::PhysicsSystem> System; // made with the first body
		Scope<ExactBroadPhase> BroadPhaseView;
		JPH::NarrowPhaseQuery Queries; // through BroadPhaseView, as those of characters

		glm::vec3 Gravity;
		bool Synced = false;  // whether the bodies stand for the components
		bool Stepped = false; // whether Jolt has a contact cache to copy

		BodySources Sources;
		std::set<UUID> Unsettled; // bodies that the next sync has to look at although their components are the same
		std::map<UUID, BodyRecord> Records;
		std::map<UUID, CharacterRecord> Characters;
		std::vector<JointRecord> Joints;         // in the order Jolt holds them
		std::map<JointKey, size_t> JointIndices; // into Joints
		std::map<JointKey, UUID> HeldTo;         // the ConnectedEntity that each joint has held to at least once
		JPH::Ref<JointedPairs> Jointed = new JointedPairs();
		std::map<PairKey, TouchState> Touching;
		IndexAllocator BodyIds;
		IndexAllocator ConstraintIds;
		IndexAllocator CharacterIds;
		std::map<UUID, uint64_t> Failed; // bodies that could not be made, by what was tried
		std::vector<JPH::BodyID> NewBodies;
		std::vector<JPH::AABox> Wakes;
		std::set<std::pair<UUID, std::string>> Reported;
		std::vector<std::string> Problems;
		PhysicsCommands Commands;
	};
}
