#include "gbpch.h"

#include <Jolt/Jolt.h>

#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Physics/Internal/JoltConversions.h"
#include "Gambit/Physics/Internal/PhysicsWorldImpl.h"

#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>

// Fixed, hinge and distance joints between an entity's body and another's (or the world), and how they break.

namespace Gambit
{
	namespace
	{
		struct WantedJoint
		{
			UUID Entity;
			JointKind Kind = JointKind::Fixed;
			JointFrame Frame;
			JointParams Params;
		};

		[[nodiscard]] float Sanitize(float value, float minimum, float maximum, float fallback)
		{
			return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
		}

		[[nodiscard]] float BreakLimit(float value)
		{
			return Sanitize(value, 0.0f, 1.0e12f, 0.0f);
		}

		[[nodiscard]] std::vector<WantedJoint> GatherJoints(World& world)
		{
			std::vector<WantedJoint> wanted;
			for (const auto [handle, joint, id] : world.View<FixedJointComponent, IDComponent>().each())
			{
				if (!joint.IsBroken)
				{
					WantedJoint& added = wanted.emplace_back();
					added.Entity = id.ID;
					added.Kind = JointKind::Fixed;
					added.Frame = { joint.ConnectedEntity, joint.Anchor, {}, {} };
					added.Params.BreakForce = BreakLimit(joint.BreakForce);
					added.Params.BreakTorque = BreakLimit(joint.BreakTorque);
				}
			}
			for (const auto [handle, joint, id] : world.View<HingeJointComponent, IDComponent>().each())
			{
				if (!joint.IsBroken)
				{
					WantedJoint& added = wanted.emplace_back();
					added.Entity = id.ID;
					added.Kind = JointKind::Hinge;
					added.Frame = { joint.ConnectedEntity, joint.Anchor, {}, joint.Axis };
					JointParams& params = added.Params;
					params.Limited = joint.LimitsEnabled;
					params.Min = JPH::DegreesToRadians(Sanitize(joint.MinAngleDeg, -180.0f, 0.0f, 0.0f));
					params.Max = JPH::DegreesToRadians(Sanitize(joint.MaxAngleDeg, 0.0f, 180.0f, 0.0f));
					params.Motor = joint.MotorEnabled;
					params.MotorSpeed = JPH::DegreesToRadians(Sanitize(joint.MotorSpeedDeg, -36000.0f, 36000.0f, 0.0f));
					params.MaxMotorTorque = Sanitize(joint.MaxMotorTorque, 0.0f, 1.0e12f, 0.0f);
					params.BreakForce = BreakLimit(joint.BreakForce);
					params.BreakTorque = BreakLimit(joint.BreakTorque);
				}
			}
			for (const auto [handle, joint, id] : world.View<DistanceJointComponent, IDComponent>().each())
			{
				if (!joint.IsBroken)
				{
					WantedJoint& added = wanted.emplace_back();
					added.Entity = id.ID;
					added.Kind = JointKind::Distance;
					added.Frame = { joint.ConnectedEntity, joint.Anchor, joint.ConnectedAnchor, {} };
					added.Params.Min = Sanitize(joint.MinDistance, -1.0f, 1.0e6f, -1.0f);
					added.Params.Max = Sanitize(joint.MaxDistance, -1.0f, 1.0e6f, -1.0f);
					added.Params.BreakForce = BreakLimit(joint.BreakForce);
				}
			}
			std::ranges::sort(wanted, [](const WantedJoint& a, const WantedJoint& b) {
				return a.Entity != b.Entity ? a.Entity < b.Entity : a.Kind < b.Kind;
			});
			return wanted;
		}

		// The distances a distance joint keeps: negative ones are the distance when it was made.
		[[nodiscard]] std::pair<float, float> Distances(const JointParams& params, float initial)
		{
			const float minimum = params.Min < 0.0f ? initial : params.Min;
			const float maximum = params.Max < 0.0f ? initial : params.Max;
			return { std::min(minimum, maximum), std::max(minimum, maximum) };
		}

		// What a joint takes on without being made anew.
		void ApplyJointParams(const JointRecord& record)
		{
			const JointParams& params = record.Params;
			if (record.Kind == JointKind::Hinge)
			{
				auto& hinge = static_cast<JPH::HingeConstraint&>(*record.Constraint);
				if (params.Limited)
				{
					hinge.SetLimits(params.Min, params.Max);
				}
				else
				{
					hinge.SetLimits(-JPH::JPH_PI, JPH::JPH_PI);
				}
				hinge.GetMotorSettings().SetTorqueLimit(params.MaxMotorTorque);
				hinge.SetTargetAngularVelocity(params.MotorSpeed);
				hinge.SetMotorState(params.Motor ? JPH::EMotorState::Velocity : JPH::EMotorState::Off);
			}
			else if (record.Kind == JointKind::Distance)
			{
				const auto [minimum, maximum] = Distances(params, record.InitialDistance);
				static_cast<JPH::DistanceConstraint&>(*record.Constraint).SetDistance(minimum, maximum);
			}
		}

		// Settings in the local space of the two bodies, so that the same joint can be made again for a copy.
		[[nodiscard]] JPH::Ref<JPH::TwoBodyConstraintSettings> MakeSettings(
			const WantedJoint& wanted, const JPH::Body& first, const JPH::Body& second, const glm::vec3& anchor,
			const glm::vec3& connectedAnchor, const glm::vec3& axis)
		{
			const JPH::RMat44 firstInverse = first.GetCenterOfMassTransform().InversedRotationTranslation();
			const JPH::RMat44 secondInverse = second.GetCenterOfMassTransform().InversedRotationTranslation();
			const JPH::Quat firstRotation = first.GetRotation().Conjugated();
			const JPH::Quat secondRotation = second.GetRotation().Conjugated();
			const JPH::Vec3 point = ToJolt(anchor);
			switch (wanted.Kind)
			{
				case JointKind::Fixed:
				{
					auto* settings = new JPH::FixedConstraintSettings();
					settings->mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings->mPoint1 = firstInverse * point;
					settings->mPoint2 = secondInverse * point;
					settings->mAxisX1 = firstRotation * JPH::Vec3::sAxisX();
					settings->mAxisY1 = firstRotation * JPH::Vec3::sAxisY();
					settings->mAxisX2 = secondRotation * JPH::Vec3::sAxisX();
					settings->mAxisY2 = secondRotation * JPH::Vec3::sAxisY();
					return settings;
				}
				case JointKind::Hinge:
				{
					auto* settings = new JPH::HingeConstraintSettings();
					settings->mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					const JPH::Vec3 hinge = ToJolt(axis);
					const JPH::Vec3 normal = hinge.GetNormalizedPerpendicular();
					settings->mPoint1 = firstInverse * point;
					settings->mPoint2 = secondInverse * point;
					settings->mHingeAxis1 = firstRotation * hinge;
					settings->mNormalAxis1 = firstRotation * normal;
					settings->mHingeAxis2 = secondRotation * hinge;
					settings->mNormalAxis2 = secondRotation * normal;
					return settings;
				}
				case JointKind::Distance:
				{
					auto* settings = new JPH::DistanceConstraintSettings();
					settings->mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings->mPoint1 = firstInverse * ToJolt(connectedAnchor);
					settings->mPoint2 = secondInverse * point;
					return settings;
				}
			}
			return nullptr;
		}
	}

	void PhysicsWorld::Impl::AddJoint(JointRecord& record, JPH::Body& first, JPH::Body& second)
	{
		record.Constraint = static_cast<JPH::TwoBodyConstraint*>(record.Settings->Create(first, second));
		record.Constraint->SetConstraintPriority(record.Index);
		ApplyJointParams(record);
		System->AddConstraint(record.Constraint);
	}

	// Jolt fills the gap with its last constraint; the list does the same, so that a copy adds them in Jolt's order.
	void PhysicsWorld::Impl::RemoveJoint(size_t index)
	{
		JointRecord& record = Joints[index];
		const JPH::BodyID first = record.Frame.Connected.IsValid() ? FindBody(record.Frame.Connected) : JPH::BodyID();
		const JPH::BodyID second = FindBody(record.Entity);
		System->RemoveConstraint(record.Constraint);
		for (const JPH::BodyID& body : { first, second })
		{
			if (!body.IsInvalid())
			{
				Bodies_().ActivateBody(body);
			}
		}
		ConstraintIds.Release(record.Index);
		if (index + 1 != Joints.size())
		{
			Joints[index] = std::move(Joints.back());
		}
		Joints.pop_back();
	}

	void PhysicsWorld::Impl::RemoveJointsOf(UUID entity)
	{
		for (size_t index = Joints.size(); index-- > 0;)
		{
			if (Joints[index].Entity == entity || Joints[index].Frame.Connected == entity)
			{
				RemoveJoint(index);
			}
		}
	}

	void PhysicsWorld::Impl::SyncJoints(World& world)
	{
		const std::vector<WantedJoint> wanted = GatherJoints(world);
		const auto find = [&wanted](const JointRecord& record) -> const WantedJoint* {
			const auto found = std::ranges::find_if(wanted, [&record](const WantedJoint& joint) {
				return joint.Entity == record.Entity && joint.Kind == record.Kind;
			});
			return found == wanted.end() ? nullptr : &*found;
		};
		for (size_t index = Joints.size(); index-- > 0;)
		{
			const WantedJoint* joint = find(Joints[index]);
			if (joint == nullptr || !(joint->Frame == Joints[index].Frame))
			{
				RemoveJoint(index);
			}
		}

		for (const WantedJoint& joint : wanted)
		{
			const auto existing = std::ranges::find_if(Joints, [&joint](const JointRecord& record) {
				return record.Entity == joint.Entity && record.Kind == joint.Kind;
			});
			if (existing != Joints.end())
			{
				if (!(existing->Params == joint.Params))
				{
					existing->Params = joint.Params;
					ApplyJointParams(*existing);
					System->GetBodyInterface().ActivateConstraint(existing->Constraint);
				}
				continue;
			}

			const UUID connected = joint.Frame.Connected;
			if (connected == joint.Entity)
			{
				Report(&world, joint.Entity, "a joint cannot connect a body to itself");
				continue;
			}
			const JPH::BodyID own = FindBody(joint.Entity);
			const JPH::BodyID other = connected.IsValid() ? FindBody(connected) : JPH::BodyID();
			if (own.IsInvalid() || (connected.IsValid() && other.IsInvalid()))
			{
				Report(
					&world, joint.Entity,
					own.IsInvalid() ? "a joint needs a body on its entity"
									: "a joint's ConnectedEntity is missing or has no body");
				continue;
			}
			const JPH::BodyLockInterface& locks = System->GetBodyLockInterfaceNoLock();
			JPH::Body* first = connected.IsValid() ? locks.TryGetBody(other) : &JPH::Body::sFixedToWorld;
			JPH::Body* second = locks.TryGetBody(own);
			if (first == nullptr || second == nullptr)
			{
				continue;
			}
			if (!first->IsDynamic() && !second->IsDynamic())
			{
				Report(&world, joint.Entity, "a joint between two bodies that forces cannot move does nothing");
				continue;
			}

			const Entity entity = world.TryGetEntity(joint.Entity);
			const glm::mat4 ownTransform = world.ComputeWorldTransform(entity);
			const glm::vec3 anchor = glm::vec3(ownTransform * glm::vec4(joint.Frame.Anchor, 1.0f));
			glm::vec3 connectedAnchor = joint.Frame.ConnectedAnchor;
			if (connected.IsValid())
			{
				connectedAnchor = glm::vec3(
					world.ComputeWorldTransform(world.TryGetEntity(connected))
					* glm::vec4(joint.Frame.ConnectedAnchor, 1.0f));
			}
			glm::vec3 axis = glm::mat3(ownTransform) * joint.Frame.Axis;
			if (!IsUsablePosition(anchor) || !IsUsablePosition(connectedAnchor))
			{
				Report(&world, joint.Entity, "a joint's anchor is not finite or too large");
				continue;
			}
			if (joint.Kind == JointKind::Hinge)
			{
				const float length = glm::length(axis);
				if (!(length > 1.0e-6f) || !std::isfinite(length))
				{
					Report(&world, joint.Entity, "a hinge needs an axis");
					continue;
				}
				axis /= length;
			}

			JointRecord record;
			record.Entity = joint.Entity;
			record.Kind = joint.Kind;
			record.Frame = joint.Frame;
			record.Params = joint.Params;
			record.InitialDistance = glm::distance(anchor, connectedAnchor);
			record.Settings = MakeSettings(joint, *first, *second, anchor, connectedAnchor, axis);
			record.Index = ConstraintIds.Allocate();
			AddJoint(record, *first, *second);
			System->GetBodyInterface().ActivateConstraint(record.Constraint);
			Joints.push_back(std::move(record));
		}
	}

	void PhysicsWorld::Impl::BreakJoints(World& world, float subStep)
	{
		struct Broken
		{
			UUID Entity;
			UUID Connected;
			JointKind Kind;
			float Force;
			float Torque;
		};
		std::vector<Broken> broken;
		for (const JointRecord& record : Joints)
		{
			const JointParams& params = record.Params;
			if (params.BreakForce <= 0.0f && params.BreakTorque <= 0.0f)
			{
				continue;
			}
			const JPH::Body& second = *record.Constraint->GetBody2();
			const JPH::Body& first = *record.Constraint->GetBody1();
			if (!second.IsActive() && !(first.GetID().IsInvalid() ? false : first.IsActive()))
			{
				continue; // nothing solved, the impulses are old
			}
			float force = 0.0f;
			float torque = 0.0f;
			switch (record.Kind)
			{
				case JointKind::Fixed:
				{
					const auto& fixed = static_cast<const JPH::FixedConstraint&>(*record.Constraint);
					force = fixed.GetTotalLambdaPosition().Length() / subStep;
					torque = fixed.GetTotalLambdaRotation().Length() / subStep;
					break;
				}
				case JointKind::Hinge:
				{
					const auto& hinge = static_cast<const JPH::HingeConstraint&>(*record.Constraint);
					force = hinge.GetTotalLambdaPosition().Length() / subStep;
					const JPH::Vector<2> rotation = hinge.GetTotalLambdaRotation();
					const float limit = hinge.GetTotalLambdaRotationLimits();
					torque = JPH::Vec3(rotation[0], rotation[1], limit).Length() / subStep;
					break;
				}
				case JointKind::Distance:
					force =
						std::abs(
							static_cast<const JPH::DistanceConstraint&>(*record.Constraint).GetTotalLambdaPosition())
						/ subStep;
					break;
			}
			if ((params.BreakForce > 0.0f && force > params.BreakForce)
			    || (params.BreakTorque > 0.0f && torque > params.BreakTorque))
			{
				broken.push_back({ record.Entity, record.Frame.Connected, record.Kind, force, torque });
			}
		}
		std::ranges::sort(broken, [](const Broken& a, const Broken& b) {
			return a.Entity != b.Entity ? a.Entity < b.Entity : a.Kind < b.Kind;
		});
		for (const Broken& joint : broken)
		{
			const auto found = std::ranges::find_if(Joints, [&joint](const JointRecord& record) {
				return record.Entity == joint.Entity && record.Kind == joint.Kind;
			});
			RemoveJoint(static_cast<size_t>(found - Joints.begin()));
			Entity entity = world.TryGetEntity(joint.Entity);
			if (joint.Kind == JointKind::Fixed)
			{
				entity.GetComponent<FixedJointComponent>().IsBroken = true;
			}
			else if (joint.Kind == JointKind::Hinge)
			{
				entity.GetComponent<HingeJointComponent>().IsBroken = true;
			}
			else
			{
				entity.GetComponent<DistanceJointComponent>().IsBroken = true;
			}
			world.Events<JointBrokenEvent>().Emplace(joint.Entity, joint.Connected, joint.Force, joint.Torque);
		}
	}
}
