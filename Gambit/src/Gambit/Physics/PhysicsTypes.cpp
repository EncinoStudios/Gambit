#include "gbpch.h"

#include "Gambit/ECS/EventReflection.h"
#include "Gambit/Physics/Components/PhysicsComponents.h"
#include "Gambit/Physics/PhysicsEvents.h"
#include "Gambit/Reflection/TypeRegistry.h"

namespace Gambit
{
	namespace
	{
		template<ContactPhase Phase>
		void RegisterContactEvent(TypeRegistry& registry, std::string_view name)
		{
			using Event = ContactEvent<Phase>;
			registry.RegisterStruct<Event>(name)
				.Field("EntityA", &Event::EntityA)
				.Field("EntityB", &Event::EntityB)
				.Field("Point", &Event::Point)
				.Field("Normal", &Event::Normal)
				.Field("Impulse", &Event::Impulse);
			RegisterWorldEvent<Event>(registry);
		}

		void RegisterBodyComponents(TypeRegistry& registry)
		{
			registry.RegisterEnum<BodyType>("BodyType")
				.Value("Static", BodyType::Static)
				.Value("Dynamic", BodyType::Dynamic)
				.Value("Kinematic", BodyType::Kinematic);
			registry.RegisterEnum<MotionQuality>("MotionQuality")
				.Value("Discrete", MotionQuality::Discrete)
				.Value("LinearCast", MotionQuality::LinearCast);
			registry.RegisterStruct<AxisFlags>("AxisFlags")
				.Field("X", &AxisFlags::X)
				.Field("Y", &AxisFlags::Y)
				.Field("Z", &AxisFlags::Z);

			registry.RegisterComponent<RigidBodyComponent>("RigidBody")
				.Field("Type", &RigidBodyComponent::Type)
				.Field(
					"Mass", &RigidBodyComponent::Mass, Attr::Range{ 0.0, 1.0e9 },
					Attr::Tooltip{ "Kilograms; 0 = from the shapes" })
				.Field("LinearDamping", &RigidBodyComponent::LinearDamping, Attr::Range{ 0.0, 100.0 })
				.Field("AngularDamping", &RigidBodyComponent::AngularDamping, Attr::Range{ 0.0, 100.0 })
				.Field("GravityFactor", &RigidBodyComponent::GravityFactor, Attr::Range{ -100.0, 100.0 })
				.Field("Friction", &RigidBodyComponent::Friction, Attr::Range{ 0.0, 100.0 })
				.Field("Restitution", &RigidBodyComponent::Restitution, Attr::Range{ 0.0, 1.0 })
				.Field("IsSensor", &RigidBodyComponent::IsSensor)
				.Field("AllowSleeping", &RigidBodyComponent::AllowSleeping)
				.Field("MotionQuality", &RigidBodyComponent::Quality)
				.Field("LockTranslation", &RigidBodyComponent::LockTranslation)
				.Field("LockRotation", &RigidBodyComponent::LockRotation)
				.Field("Layer", &RigidBodyComponent::Layer, Attr::Tooltip{ "A layer of Physics.Layers" })
				.Field("LinearVelocity", &RigidBodyComponent::LinearVelocity)
				.Field("AngularVelocity", &RigidBodyComponent::AngularVelocity);

			registry.RegisterComponent<BoxColliderComponent>("BoxCollider")
				.Field("HalfExtents", &BoxColliderComponent::HalfExtents)
				.Field("Offset", &BoxColliderComponent::Offset)
				.Field("Rotation", &BoxColliderComponent::Rotation);
			registry.RegisterComponent<SphereColliderComponent>("SphereCollider")
				.Field("Radius", &SphereColliderComponent::Radius)
				.Field("Offset", &SphereColliderComponent::Offset);
			registry.RegisterComponent<CapsuleColliderComponent>("CapsuleCollider")
				.Field("Radius", &CapsuleColliderComponent::Radius)
				.Field("HalfHeight", &CapsuleColliderComponent::HalfHeight)
				.Field("Offset", &CapsuleColliderComponent::Offset)
				.Field("Rotation", &CapsuleColliderComponent::Rotation);
			registry.RegisterComponent<CylinderColliderComponent>("CylinderCollider")
				.Field("Radius", &CylinderColliderComponent::Radius)
				.Field("HalfHeight", &CylinderColliderComponent::HalfHeight)
				.Field("Offset", &CylinderColliderComponent::Offset)
				.Field("Rotation", &CylinderColliderComponent::Rotation);
			registry.RegisterComponent<ConvexHullColliderComponent>("ConvexHullCollider")
				.Field("Mesh", &ConvexHullColliderComponent::Mesh, Attr::AssetType{ "Mesh" })
				.Field("Points", &ConvexHullColliderComponent::Points, Attr::Tooltip{ "Used when no mesh is set" })
				.Field("Offset", &ConvexHullColliderComponent::Offset)
				.Field("Rotation", &ConvexHullColliderComponent::Rotation);
			registry.RegisterComponent<MeshColliderComponent>("MeshCollider")
				.Field("Mesh", &MeshColliderComponent::Mesh, Attr::AssetType{ "Mesh" })
				.Field("Offset", &MeshColliderComponent::Offset)
				.Field("Rotation", &MeshColliderComponent::Rotation);
		}

		void RegisterCharacterComponent(TypeRegistry& registry)
		{
			using Character = CharacterControllerComponent;
			registry.RegisterComponent<Character>("CharacterController")
				.Field("Height", &Character::Height, Attr::Range{ 0.1, 100.0 })
				.Field("Radius", &Character::Radius, Attr::Range{ 0.05, 50.0 })
				.Field("MaxSlopeDeg", &Character::MaxSlopeDeg, Attr::Range{ 0.0, 89.0 })
				.Field("StepHeight", &Character::StepHeight, Attr::Range{ 0.0, 10.0 })
				.Field("Mass", &Character::Mass, Attr::Range{ 0.0, 1.0e6 })
				.Field("MaxStrength", &Character::MaxStrength, Attr::Range{ 0.0, 1.0e9 })
				.Field(
					"GravityFactor", &Character::GravityFactor, Attr::Range{ -100.0, 100.0 },
					Attr::Tooltip{ "Of the world's gravity; 0 follows all of DesiredVelocity (climbing, flying)" })
				.Field("Layer", &Character::Layer)
				.Field("DesiredVelocity", &Character::DesiredVelocity)
				.Field("Velocity", &Character::Velocity, Attr::NotSerialized{})
				.Field("IsGrounded", &Character::IsGrounded, Attr::NotSerialized{}, Attr::ReadOnly{})
				.Field("GroundNormal", &Character::GroundNormal, Attr::NotSerialized{}, Attr::ReadOnly{})
				.Field("GroundEntity", &Character::GroundEntity, Attr::NotSerialized{}, Attr::ReadOnly{});
		}

		void RegisterJointComponents(TypeRegistry& registry)
		{
			const Attr::Tooltip CollideTooltip{ "Whether the two bodies still collide with each other" };
			registry.RegisterComponent<FixedJointComponent>("FixedJoint")
				.Field("ConnectedEntity", &FixedJointComponent::ConnectedEntity)
				.Field("Anchor", &FixedJointComponent::Anchor)
				.Field("CollideConnected", &FixedJointComponent::CollideConnected, CollideTooltip)
				.Field("BreakForce", &FixedJointComponent::BreakForce, Attr::Tooltip{ "0 = unbreakable" })
				.Field("BreakTorque", &FixedJointComponent::BreakTorque, Attr::Tooltip{ "0 = unbreakable" })
				.Field("IsBroken", &FixedJointComponent::IsBroken, Attr::NotSerialized{});

			registry.RegisterComponent<HingeJointComponent>("HingeJoint")
				.Field("ConnectedEntity", &HingeJointComponent::ConnectedEntity)
				.Field("Anchor", &HingeJointComponent::Anchor)
				.Field("Axis", &HingeJointComponent::Axis)
				.Field("CollideConnected", &HingeJointComponent::CollideConnected, CollideTooltip)
				.Field("LimitsEnabled", &HingeJointComponent::LimitsEnabled)
				.Field("MinAngleDeg", &HingeJointComponent::MinAngleDeg, Attr::Range{ -180.0, 0.0 })
				.Field("MaxAngleDeg", &HingeJointComponent::MaxAngleDeg, Attr::Range{ 0.0, 180.0 })
				.Field("MotorEnabled", &HingeJointComponent::MotorEnabled)
				.Field("MotorSpeedDeg", &HingeJointComponent::MotorSpeedDeg)
				.Field("MaxMotorTorque", &HingeJointComponent::MaxMotorTorque)
				.Field("BreakForce", &HingeJointComponent::BreakForce, Attr::Tooltip{ "0 = unbreakable" })
				.Field("BreakTorque", &HingeJointComponent::BreakTorque, Attr::Tooltip{ "0 = unbreakable" })
				.Field("IsBroken", &HingeJointComponent::IsBroken, Attr::NotSerialized{});

			registry.RegisterComponent<DistanceJointComponent>("DistanceJoint")
				.Field("ConnectedEntity", &DistanceJointComponent::ConnectedEntity)
				.Field("Anchor", &DistanceJointComponent::Anchor)
				.Field("ConnectedAnchor", &DistanceJointComponent::ConnectedAnchor)
				.Field("CollideConnected", &DistanceJointComponent::CollideConnected, CollideTooltip)
				.Field("MinDistance", &DistanceJointComponent::MinDistance, Attr::Tooltip{ "-1 = as made" })
				.Field("MaxDistance", &DistanceJointComponent::MaxDistance, Attr::Tooltip{ "-1 = as made" })
				.Field("BreakForce", &DistanceJointComponent::BreakForce, Attr::Tooltip{ "0 = unbreakable" })
				.Field("IsBroken", &DistanceJointComponent::IsBroken, Attr::NotSerialized{});
		}
	}

	void RegisterPhysicsTypes(TypeRegistry& registry)
	{
		RegisterBodyComponents(registry);
		RegisterCharacterComponent(registry);
		RegisterJointComponents(registry);

		RegisterContactEvent<ContactPhase::CollisionEnter>(registry, "CollisionEnter");
		RegisterContactEvent<ContactPhase::CollisionStay>(registry, "CollisionStay");
		RegisterContactEvent<ContactPhase::CollisionExit>(registry, "CollisionExit");
		RegisterContactEvent<ContactPhase::TriggerEnter>(registry, "TriggerEnter");
		RegisterContactEvent<ContactPhase::TriggerExit>(registry, "TriggerExit");

		registry.RegisterStruct<JointBrokenEvent>("JointBroken")
			.Field("Entity", &JointBrokenEvent::Entity)
			.Field("ConnectedEntity", &JointBrokenEvent::ConnectedEntity)
			.Field("Force", &JointBrokenEvent::Force)
			.Field("Torque", &JointBrokenEvent::Torque);
		RegisterWorldEvent<JointBrokenEvent>(registry);
	}
}
