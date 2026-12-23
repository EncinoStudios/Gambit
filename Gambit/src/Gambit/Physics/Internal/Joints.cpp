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
#include <Jolt/Physics/PhysicsStepListener.h>

// Fixed, hinge and distance joints between an entity's body and another's (or the world), and how they break.

namespace Gambit
{
	namespace
	{
		struct WantedJoint
		{
			JointKey Key;
			JointFrame Frame;
			JointParams Params;
		};

		[[nodiscard]] bool CanBreak(const JointRecord& record)
		{
			return record.Params.BreakForce > 0.0f || record.Params.BreakTorque > 0.0f;
		}

		// Notes what the solver did for the joint in the last collision step.
		void RaisePeak(JointRecord& record)
		{
			const JPH::Body& second = *record.Constraint->GetBody2();
			const JPH::Body& first = *record.Constraint->GetBody1();
			if (!second.IsActive() && !(first.GetID().IsInvalid() ? false : first.IsActive()))
			{
				return; // nothing solved, the impulses are old
			}
			float force = 0.0f;
			float torque = 0.0f;
			switch (record.Key.Kind)
			{
				case JointKind::Fixed:
				{
					const auto& fixed = static_cast<const JPH::FixedConstraint&>(*record.Constraint);
					force = fixed.GetTotalLambdaPosition().Length();
					torque = fixed.GetTotalLambdaRotation().Length();
					break;
				}
				case JointKind::Hinge:
				{
					const auto& hinge = static_cast<const JPH::HingeConstraint&>(*record.Constraint);
					force = hinge.GetTotalLambdaPosition().Length();
					const JPH::Vector<2> rotation = hinge.GetTotalLambdaRotation();
					torque = JPH::Vec3(rotation[0], rotation[1], hinge.GetTotalLambdaRotationLimits()).Length();
					break;
				}
				case JointKind::Distance:
					force = std::abs(
						static_cast<const JPH::DistanceConstraint&>(*record.Constraint).GetTotalLambdaPosition());
					break;
			}
			record.PeakForceImpulse = std::max(record.PeakForceImpulse, force);
			record.PeakTorqueImpulse = std::max(record.PeakTorqueImpulse, torque);
		}

		// Jolt keeps the impulses of the last collision step only: this reads them before each next one.
		class PeakListener final : public JPH::PhysicsStepListener
		{
		public:
			explicit PeakListener(std::vector<JointRecord>& joints)
				: m_Joints(joints)
			{}

			void OnStep(const JPH::PhysicsStepListenerContext& context) override
			{
				if (context.mIsFirstStep)
				{
					return;
				}
				for (JointRecord& record : m_Joints)
				{
					if (CanBreak(record))
					{
						RaisePeak(record);
					}
				}
			}

		private:
			std::vector<JointRecord>& m_Joints;
		};

		[[nodiscard]] float Sanitize(float value, float minimum, float maximum, float fallback)
		{
			return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
		}

		[[nodiscard]] float BreakLimit(float value)
		{
			return Sanitize(value, 0.0f, 1.0e12f, 0.0f);
		}

		// Every joint that should hold, by entity and kind.
		[[nodiscard]] std::vector<WantedJoint> GatherJoints(World& world)
		{
			std::vector<WantedJoint> wanted;
			const auto add = [&wanted](UUID entity, JointKind kind, const auto& joint) -> WantedJoint& {
				WantedJoint& added = wanted.emplace_back();
				added.Key = { entity, kind };
				added.Frame.Connected = joint.ConnectedEntity;
				added.Frame.Anchor = joint.Anchor;
				added.Params.CollideConnected = joint.CollideConnected;
				added.Params.BreakForce = BreakLimit(joint.BreakForce);
				return added;
			};
			for (const auto [handle, joint, id] : world.View<FixedJointComponent, IDComponent>().each())
			{
				if (!joint.IsBroken)
				{
					add(id.ID, JointKind::Fixed, joint).Params.BreakTorque = BreakLimit(joint.BreakTorque);
				}
			}
			for (const auto [handle, joint, id] : world.View<HingeJointComponent, IDComponent>().each())
			{
				if (!joint.IsBroken)
				{
					WantedJoint& added = add(id.ID, JointKind::Hinge, joint);
					added.Frame.Axis = joint.Axis;
					JointParams& params = added.Params;
					params.Limited = joint.LimitsEnabled;
					params.Min = JPH::DegreesToRadians(Sanitize(joint.MinAngleDeg, -180.0f, 0.0f, 0.0f));
					params.Max = JPH::DegreesToRadians(Sanitize(joint.MaxAngleDeg, 0.0f, 180.0f, 0.0f));
					params.Motor = joint.MotorEnabled;
					params.MotorSpeed = JPH::DegreesToRadians(Sanitize(joint.MotorSpeedDeg, -36000.0f, 36000.0f, 0.0f));
					params.MaxMotorTorque = Sanitize(joint.MaxMotorTorque, 0.0f, 1.0e12f, 0.0f);
					params.BreakTorque = BreakLimit(joint.BreakTorque);
				}
			}
			for (const auto [handle, joint, id] : world.View<DistanceJointComponent, IDComponent>().each())
			{
				if (!joint.IsBroken)
				{
					WantedJoint& added = add(id.ID, JointKind::Distance, joint);
					added.Frame.ConnectedAnchor = joint.ConnectedAnchor;
					added.Params.Min = Sanitize(joint.MinDistance, -1.0f, 1.0e6f, -1.0f);
					added.Params.Max = Sanitize(joint.MaxDistance, -1.0f, 1.0e6f, -1.0f);
				}
			}
			std::ranges::sort(wanted, {}, &WantedJoint::Key);
			return wanted;
		}

		// The distances a distance joint keeps: negative ones are the distance when it was made.
		[[nodiscard]] std::pair<float, float> Distances(const JointParams& params, float initial)
		{
			const float minimum = params.Min < 0.0f ? initial : params.Min;
			const float maximum = params.Max < 0.0f ? initial : params.Max;
			return { std::min(minimum, maximum), std::max(minimum, maximum) };
		}

		// Settings in the local space of the two bodies, so that the same joint can be made again for a copy.
		[[nodiscard]] JPH::Ref<JPH::TwoBodyConstraintSettings> MakeSettings(
			JointKind kind, const JPH::Body& first, const JPH::Body& second, const glm::vec3& anchor,
			const glm::vec3& connectedAnchor, const glm::vec3& axis)
		{
			const JPH::RMat44 firstInverse = first.GetCenterOfMassTransform().InversedRotationTranslation();
			const JPH::RMat44 secondInverse = second.GetCenterOfMassTransform().InversedRotationTranslation();
			const JPH::Quat firstRotation = first.GetRotation().Conjugated();
			const JPH::Quat secondRotation = second.GetRotation().Conjugated();
			const JPH::Vec3 point = ToJolt(anchor);
			switch (kind)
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

	void PhysicsWorld::Impl::AddJoint(JointRecord record, JPH::Body& first, JPH::Body& second)
	{
		record.Constraint = static_cast<JPH::TwoBodyConstraint*>(record.Settings->Create(first, second));
		record.Constraint->SetConstraintPriority(record.Index);
		record.HoldsPair = false;
		ApplyJointParams(record);
		System->AddConstraint(record.Constraint);
		JointIndices.emplace(record.Key, Joints.size());
		HeldTo.insert_or_assign(record.Key, record.Frame.Connected);
		Joints.push_back(std::move(record));
	}

	// What a joint takes on without being made anew.
	void PhysicsWorld::Impl::ApplyJointParams(JointRecord& record)
	{
		const JointParams& params = record.Params;
		HoldPair(record, !params.CollideConnected);
		if (record.Key.Kind == JointKind::Hinge)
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
		else if (record.Key.Kind == JointKind::Distance)
		{
			const auto [minimum, maximum] = Distances(params, record.InitialDistance);
			static_cast<JPH::DistanceConstraint&>(*record.Constraint).SetDistance(minimum, maximum);
		}
	}

	void PhysicsWorld::Impl::HoldPair(JointRecord& record, bool hold)
	{
		JPH::Body& first = *record.Constraint->GetBody1();
		JPH::Body& second = *record.Constraint->GetBody2();
		if (first.GetID().IsInvalid() || hold == record.HoldsPair)
		{
			return; // the world collides with nothing
		}
		const uint32_t a = first.GetID().GetIndex();
		const uint32_t b = second.GetID().GetIndex();
		if (hold)
		{
			Jointed->Hold(a, b);
			first.SetCollisionGroup(Jointed->GroupOf(a));
			second.SetCollisionGroup(Jointed->GroupOf(b));
		}
		else
		{
			Jointed->LetGo(a, b);
		}
		record.HoldsPair = hold;
	}

	// Jolt fills the gap with its last constraint; the list does the same, so that a copy adds them in Jolt's order.
	void PhysicsWorld::Impl::RemoveJoint(size_t index)
	{
		JointRecord& record = Joints[index];
		const JPH::BodyID first = record.Constraint->GetBody1()->GetID();
		const JPH::BodyID second = record.Constraint->GetBody2()->GetID();
		HoldPair(record, false);
		System->RemoveConstraint(record.Constraint);
		for (const JPH::BodyID& body : { first, second })
		{
			if (!body.IsInvalid())
			{
				Bodies_().ActivateBody(body);
			}
		}
		ConstraintIds.Release(record.Index);
		JointIndices.erase(record.Key);
		if (index + 1 != Joints.size())
		{
			Joints[index] = std::move(Joints.back());
			JointIndices[Joints[index].Key] = index;
		}
		Joints.pop_back();
	}

	void PhysicsWorld::Impl::RemoveJointsOf(UUID entity)
	{
		for (size_t index = Joints.size(); index-- > 0;)
		{
			if (Joints[index].Frame.Body == entity || Joints[index].Frame.ConnectedBody == entity)
			{
				RemoveJoint(index);
			}
		}
	}

	UUID PhysicsWorld::Impl::FindBodyEntity(World& world, UUID entity) const
	{
		for (Entity current = world.TryGetEntity(entity); current; current = world.GetParent(current))
		{
			const UUID id = current.GetUUID();
			if (!FindBody(id).IsInvalid())
			{
				return id;
			}
			if (current.HasComponent<RigidBodyComponent>() || current.HasComponent<CharacterControllerComponent>())
			{
				break; // it should have a body, but its content makes none: not the business of one further up
			}
		}
		return {};
	}

	void PhysicsWorld::Impl::SyncJoints(World& world)
	{
		std::vector<WantedJoint> wanted = GatherJoints(world);
		for (WantedJoint& joint : wanted)
		{
			joint.Frame.Body = FindBodyEntity(world, joint.Key.Entity);
			joint.Frame.ConnectedBody = FindBodyEntity(world, joint.Frame.Connected);
		}
		for (size_t index = Joints.size(); index-- > 0;)
		{
			const auto joint = std::ranges::lower_bound(wanted, Joints[index].Key, {}, &WantedJoint::Key);
			if (joint == wanted.end() || joint->Key != Joints[index].Key || !(joint->Frame == Joints[index].Frame))
			{
				RemoveJoint(index);
			}
		}
		std::erase_if(HeldTo, [&wanted](const auto& held) {
			const auto joint = std::ranges::lower_bound(wanted, held.first, {}, &WantedJoint::Key);
			return joint == wanted.end() || joint->Key != held.first || joint->Frame.Connected != held.second;
		});

		for (const WantedJoint& joint : wanted)
		{
			if (const auto existing = JointIndices.find(joint.Key); existing != JointIndices.end())
			{
				JointRecord& record = Joints[existing->second];
				if (!(record.Params == joint.Params))
				{
					record.Params = joint.Params;
					ApplyJointParams(record);
					System->GetBodyInterface().ActivateConstraint(record.Constraint);
				}
				continue;
			}
			MakeJoint(world, joint.Key, joint.Frame, joint.Params);
		}
	}

	void
	PhysicsWorld::Impl::MakeJoint(World& world, const JointKey& key, const JointFrame& frame, const JointParams& params)
	{
		if (!frame.Body.IsValid())
		{
			Report(world, key.Entity, "a joint needs a body on its entity or above it");
			return;
		}
		if (frame.Connected.IsValid() && !frame.ConnectedBody.IsValid())
		{
			// Play that destroys or disables what something hangs from is no mistake in the content.
			const Entity connected = world.TryGetEntity(frame.Connected);
			if (HeldTo.contains(key) || (connected && connected.HasComponent<InactiveComponent>()))
			{
				return;
			}
			Report(world, key.Entity, "a joint's ConnectedEntity is missing or has no body");
			return;
		}
		if (frame.ConnectedBody == frame.Body)
		{
			Report(world, key.Entity, "a joint cannot connect a body to itself");
			return;
		}
		const JPH::BodyLockInterface& locks = System->GetBodyLockInterfaceNoLock();
		JPH::Body* first =
			frame.Connected.IsValid() ? locks.TryGetBody(FindBody(frame.ConnectedBody)) : &JPH::Body::sFixedToWorld;
		JPH::Body* second = locks.TryGetBody(FindBody(frame.Body));
		GB_CORE_VERIFY(first != nullptr && second != nullptr, "a recorded body is missing");
		if (!first->IsDynamic() && !second->IsDynamic())
		{
			Report(world, key.Entity, "a joint between two bodies that forces cannot move does nothing");
			return;
		}

		const glm::mat4 ownTransform = world.ComputeWorldTransform(world.TryGetEntity(key.Entity));
		const glm::vec3 anchor = glm::vec3(ownTransform * glm::vec4(frame.Anchor, 1.0f));
		glm::vec3 connectedAnchor = frame.ConnectedAnchor;
		if (frame.Connected.IsValid())
		{
			connectedAnchor = glm::vec3(
				world.ComputeWorldTransform(world.TryGetEntity(frame.Connected))
				* glm::vec4(frame.ConnectedAnchor, 1.0f));
		}
		if (!IsUsablePosition(anchor) || !IsUsablePosition(connectedAnchor))
		{
			Report(world, key.Entity, "a joint's anchor is not finite or too large");
			return;
		}
		glm::vec3 axis = glm::mat3(ownTransform) * frame.Axis;
		if (key.Kind == JointKind::Hinge)
		{
			const float length = glm::length(axis);
			if (!(length > 1.0e-6f) || !std::isfinite(length))
			{
				Report(world, key.Entity, "a hinge needs an axis");
				return;
			}
			axis /= length;
		}

		JointRecord record;
		record.Key = key;
		record.Frame = frame;
		record.Params = params;
		record.InitialDistance = glm::distance(anchor, connectedAnchor);
		record.Settings = MakeSettings(key.Kind, *first, *second, anchor, connectedAnchor, axis);
		record.Index = ConstraintIds.Allocate();
		AddJoint(std::move(record), *first, *second);
		System->GetBodyInterface().ActivateConstraint(Joints.back().Constraint);
	}

	JPH::EPhysicsUpdateError PhysicsWorld::Impl::UpdateSystem(float deltaTime, int steps)
	{
		if (steps == 1 || std::ranges::none_of(Joints, CanBreak))
		{
			return System->Update(deltaTime, steps, Allocator.get(), Jobs.get());
		}
		PeakListener peaks(Joints);
		System->AddStepListener(&peaks);
		const JPH::EPhysicsUpdateError errors = System->Update(deltaTime, steps, Allocator.get(), Jobs.get());
		System->RemoveStepListener(&peaks);
		return errors;
	}

	void PhysicsWorld::Impl::BreakJoints(World& world, float subStep)
	{
		struct Broken
		{
			JointKey Key;
			UUID Connected;
			float Force;
			float Torque;
		};
		std::vector<Broken> broken;
		for (JointRecord& record : Joints)
		{
			if (!CanBreak(record))
			{
				continue;
			}
			RaisePeak(record);
			const JointParams& params = record.Params;
			const float force = std::exchange(record.PeakForceImpulse, 0.0f) / subStep;
			const float torque = std::exchange(record.PeakTorqueImpulse, 0.0f) / subStep;
			if ((params.BreakForce > 0.0f && force > params.BreakForce)
			    || (params.BreakTorque > 0.0f && torque > params.BreakTorque))
			{
				broken.push_back({ record.Key, record.Frame.Connected, force, torque });
			}
		}
		std::ranges::sort(broken, {}, &Broken::Key);
		for (const Broken& joint : broken)
		{
			RemoveJoint(JointIndices.at(joint.Key));
			Entity entity = world.TryGetEntity(joint.Key.Entity);
			if (joint.Key.Kind == JointKind::Fixed)
			{
				entity.GetComponent<FixedJointComponent>().IsBroken = true;
			}
			else if (joint.Key.Kind == JointKind::Hinge)
			{
				entity.GetComponent<HingeJointComponent>().IsBroken = true;
			}
			else
			{
				entity.GetComponent<DistanceJointComponent>().IsBroken = true;
			}
			world.Events<JointBrokenEvent>().Emplace(joint.Key.Entity, joint.Connected, joint.Force, joint.Torque);
		}
	}
}
