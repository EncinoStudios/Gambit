#pragma once

#include "Gambit/Core/UUID.h"
#include "Gambit/Math/Math.h"

#include <cstdint>
#include <string>
#include <vector>

// The components of the physics module (D-040, D-100). Plain data: the PhysicsSystem gives them their meaning, and they
// are the truth about every body. What gameplay changes is applied before the next step; what the simulation changes
// (transforms, velocities, ground and joint state) is written back.

namespace Gambit
{
	class TypeRegistry;

	enum class BodyType : uint8_t
	{
		Static,   // never moves by itself
		Dynamic,  // moved by forces, gravity and contacts
		Kinematic // moved by its velocity or its Transform, pushes dynamic bodies, is pushed by nothing
	};

	enum class MotionQuality : uint8_t
	{
		Discrete,  // collides where it is at each step
		LinearCast // continuous collision detection, for fast small bodies
	};

	struct AxisFlags
	{
		bool X = false;
		bool Y = false;
		bool Z = false;

		[[nodiscard]] bool operator==(const AxisFlags&) const = default;
	};

	// Makes an entity a body. Its shape comes from its own colliders and those of descendants that have no RigidBody or
	// CharacterController of their own. Colliders without any RigidBody above them are static bodies (D-105).
	struct RigidBodyComponent
	{
		BodyType Type = BodyType::Dynamic;
		float Mass = 0.0f; // kilograms; 0: from the shapes at 1000 kg per cubic metre
		float LinearDamping = 0.05f;
		float AngularDamping = 0.05f;
		float GravityFactor = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;
		bool IsSensor = false; // detects overlaps (TriggerEnter/Exit) and pushes nothing
		bool AllowSleeping = true;
		MotionQuality Quality = MotionQuality::Discrete;
		AxisFlags LockTranslation; // world axes the body cannot move along
		AxisFlags LockRotation;    // world axes the body cannot turn about
		std::string Layer = "Default";
		glm::vec3 LinearVelocity{ 0.0f };  // metres per second
		glm::vec3 AngularVelocity{ 0.0f }; // radians per second

		[[nodiscard]] bool operator==(const RigidBodyComponent&) const = default;
	};

	// Collider offsets and rotations are relative to the entity and, like sizes, scaled with it (D-100).
	struct BoxColliderComponent
	{
		glm::vec3 HalfExtents{ 0.5f };
		glm::vec3 Offset{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };

		[[nodiscard]] bool operator==(const BoxColliderComponent&) const = default;
	};

	struct SphereColliderComponent
	{
		float Radius = 0.5f;
		glm::vec3 Offset{ 0.0f };

		[[nodiscard]] bool operator==(const SphereColliderComponent&) const = default;
	};

	// Along the local Y axis; HalfHeight is half the length of the straight part.
	struct CapsuleColliderComponent
	{
		float Radius = 0.5f;
		float HalfHeight = 0.5f;
		glm::vec3 Offset{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };

		[[nodiscard]] bool operator==(const CapsuleColliderComponent&) const = default;
	};

	// Along the local Y axis.
	struct CylinderColliderComponent
	{
		float Radius = 0.5f;
		float HalfHeight = 0.5f;
		glm::vec3 Offset{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };

		[[nodiscard]] bool operator==(const CylinderColliderComponent&) const = default;
	};

	// The convex hull of a mesh's vertices, or of the points when no mesh is set.
	struct ConvexHullColliderComponent
	{
		UUID Mesh; // a Mesh asset
		std::vector<glm::vec3> Points;
		glm::vec3 Offset{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };

		[[nodiscard]] bool operator==(const ConvexHullColliderComponent&) const = default;
	};

	// The triangles of a mesh, for static and kinematic bodies only.
	struct MeshColliderComponent
	{
		UUID Mesh; // a Mesh asset
		glm::vec3 Offset{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };

		[[nodiscard]] bool operator==(const MeshColliderComponent&) const = default;
	};

	// An upright capsule that walks (Jolt CharacterVirtual), centred on the entity. Scale does not apply.
	struct CharacterControllerComponent
	{
		float Height = 1.8f; // from the bottom of the capsule to its top
		float Radius = 0.3f;
		float MaxSlopeDeg = 45.0f;  // steeper ground cannot be walked up
		float StepHeight = 0.3f;    // the highest step it walks onto
		float Mass = 70.0f;         // presses on what it stands on
		float MaxStrength = 100.0f; // the force in newtons with which it pushes bodies
		float GravityFactor = 1.0f; // of the world's gravity: less for a wall run, 0 to climb or fly
		std::string Layer = "Default";
		// What gameplay asks for, in metres per second: the horizontal part is walked, a positive Y jumps when it
		// stands. Without gravity (the world's or its own) all of it is followed.
		glm::vec3 DesiredVelocity{ 0.0f };
		// Runtime state, written by the simulation every tick.
		glm::vec3 Velocity{ 0.0f }; // how it moved; of a change by gameplay only Y counts (a launch)
		bool IsGrounded = false;
		glm::vec3 GroundNormal{ 0.0f };
		UUID GroundEntity; // what it stands on
	};

	// Joints connect the entity's body to ConnectedEntity's body, or to the world when it is null. An entity without a
	// body of its own stands for the nearest one above it that has one, so child entities can carry any number of
	// joints (D-112). Anchors are points in the space of their entity (scaled with it). Two jointed bodies pass through
	// each other unless all their joints set CollideConnected. A joint whose force exceeds BreakForce (newtons) or
	// whose torque exceeds BreakTorque (newton metres) breaks: IsBroken is set and JointBroken emitted. 0 never breaks.
	struct FixedJointComponent
	{
		UUID ConnectedEntity;
		glm::vec3 Anchor{ 0.0f };
		bool CollideConnected = false;
		float BreakForce = 0.0f;
		float BreakTorque = 0.0f;
		bool IsBroken = false; // runtime state; clearing it mends the joint
	};

	struct HingeJointComponent
	{
		UUID ConnectedEntity;
		glm::vec3 Anchor{ 0.0f };
		glm::vec3 Axis{ 0.0f, 1.0f, 0.0f }; // in the space of the entity
		bool CollideConnected = false;
		bool LimitsEnabled = false;
		float MinAngleDeg = -90.0f; // -180..0, from the pose in which the joint was made
		float MaxAngleDeg = 90.0f;  // 0..180
		bool MotorEnabled = false;
		float MotorSpeedDeg = 0.0f; // degrees per second about the axis
		float MaxMotorTorque = 100.0f;
		float BreakForce = 0.0f;
		float BreakTorque = 0.0f;
		bool IsBroken = false;
	};

	struct DistanceJointComponent
	{
		UUID ConnectedEntity;
		glm::vec3 Anchor{ 0.0f };
		glm::vec3 ConnectedAnchor{ 0.0f }; // in the space of ConnectedEntity; a world point when it is null
		bool CollideConnected = false;
		float MinDistance = -1.0f; // negative: the distance when the joint is made
		float MaxDistance = -1.0f;
		float BreakForce = 0.0f;
		bool IsBroken = false;
	};

	// Registers the enums, structs and components above and the physics world events.
	void RegisterPhysicsTypes(TypeRegistry& registry);
}
