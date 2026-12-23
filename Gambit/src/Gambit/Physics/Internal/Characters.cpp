#include "gbpch.h"

#include <Jolt/Jolt.h>

#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/DMath.h"
#include "Gambit/Physics/Internal/JoltConversions.h"
#include "Gambit/Physics/Internal/PhysicsWorldImpl.h"

#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/StateRecorderImpl.h>

// Characters (Jolt CharacterVirtual): upright capsules that walk, stand, climb steps and push bodies.

namespace Gambit
{
	namespace
	{
		constexpr float MaxSpeed = 500.0f;
		constexpr float MinRadius = 0.05f;
		// Below this the capsule is a sphere.
		constexpr float MinStraight = 0.01f;

		[[nodiscard]] float Sanitize(float value, float minimum, float maximum, float fallback)
		{
			return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
		}

		[[nodiscard]] CharacterParams ParamsOf(const CharacterControllerComponent& component)
		{
			CharacterParams params;
			params.Radius = Sanitize(component.Radius, MinRadius, 50.0f, 0.3f);
			params.Height = Sanitize(component.Height, 2.0f * params.Radius, 100.0f, 1.8f);
			params.MaxSlopeDeg = Sanitize(component.MaxSlopeDeg, 0.0f, 89.0f, 45.0f);
			params.StepHeight = Sanitize(component.StepHeight, 0.0f, 10.0f, 0.3f);
			params.Mass = Sanitize(component.Mass, 0.0f, 1.0e6f, 70.0f);
			params.MaxStrength = Sanitize(component.MaxStrength, 0.0f, 1.0e9f, 100.0f);
			return params;
		}

		[[nodiscard]] float HalfStraight(const CharacterParams& params)
		{
			return std::max(params.Height * 0.5f - params.Radius, 0.0f);
		}

		[[nodiscard]] JPH::RefConst<JPH::Shape> ShapeOf(const CharacterParams& params)
		{
			const float half = HalfStraight(params);
			if (half < MinStraight)
			{
				return new JPH::SphereShape(params.Radius);
			}
			return new JPH::CapsuleShape(half, params.Radius);
		}

		[[nodiscard]] glm::vec3 LimitSpeed(const glm::vec3& velocity)
		{
			const float speed = glm::length(velocity);
			return speed > MaxSpeed ? velocity * (MaxSpeed / speed) : velocity;
		}
	}

	void PhysicsWorld::Impl::MakeCharacter(UUID entity, CharacterRecord& record, const glm::vec3& position)
	{
		const CharacterParams& params = record.Params;
		const JPH::RefConst<JPH::Shape> shape = ShapeOf(params);
		JPH::CharacterVirtualSettings settings;
		settings.mID = JPH::CharacterID(record.CharacterIndex + 1);
		settings.mShape = shape;
		settings.mUp = JPH::Vec3::sAxisY();
		// Only contacts below the centre of the lower cap support the character.
		settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), HalfStraight(params));
		settings.mMaxSlopeAngle = JPH::DegreesToRadians(params.MaxSlopeDeg);
		settings.mMass = params.Mass;
		settings.mMaxStrength = params.MaxStrength;
		settings.mEnhancedInternalEdgeRemoval = true;
		settings.mInnerBodyShape = shape;
		settings.mInnerBodyIDOverride = record.InnerBody;
		settings.mInnerBodyLayer = MakeObjectLayer(params.Layer, true);
		record.Character = new JPH::CharacterVirtual(
			&settings, ToJolt(position), JPH::Quat::sIdentity(), entity.GetValue(), System.get());
	}

	void PhysicsWorld::Impl::RemoveCharacter(UUID entity)
	{
		const auto found = Characters.find(entity);
		if (found == Characters.end())
		{
			return;
		}
		RemoveJointsOf(entity);
		const JPH::BodyID inner = found->second.InnerBody;
		WakeAround(inner);
		CharacterIds.Release(found->second.CharacterIndex);
		Characters.erase(found); // destroys the inner body
		ReleaseBodyId(inner);
	}

	void PhysicsWorld::Impl::SyncCharacters(World& world)
	{
		std::map<UUID, entt::entity> wanted; // ordered: characters are made and moved by UUID
		for (const auto [handle, character, id] : world.View<CharacterControllerComponent, IDComponent>().each())
		{
			wanted.emplace(id.ID, handle);
		}
		std::vector<UUID> gone;
		for (const auto& [entity, record] : Characters)
		{
			if (!wanted.contains(entity))
			{
				gone.push_back(entity);
			}
		}
		for (const UUID entity : gone)
		{
			RemoveCharacter(entity);
		}

		for (const auto& [entity, handle] : wanted)
		{
			const Entity target(handle, &world);
			const auto& component = target.GetComponent<CharacterControllerComponent>();
			if (target.HasComponent<RigidBodyComponent>())
			{
				Report(world, entity, "has a CharacterController and a RigidBody: the RigidBody is ignored");
			}
			// The capsule stands upright however the entity is turned: its rotation is gameplay's (where it looks).
			const glm::vec3 position = ComputeSpace(world, target).GetPose().Position;
			if (!IsUsablePosition(position))
			{
				Report(world, entity, "its Transform is not finite or too large");
				continue;
			}
			CharacterParams params = ParamsOf(component);
			if (const std::optional<uint32_t> layer = FindLayerIndex(component.Layer))
			{
				params.Layer = *layer;
			}
			else
			{
				Report(world, entity, std::format("unknown collision layer '{}': uses the first", component.Layer));
			}

			auto found = Characters.find(entity);
			// One that crouches is made anew and goes on as it was: on its ground, from which it may jump in this tick.
			std::optional<JPH::StateRecorderImpl> state;
			bool stepped = false;
			if (found != Characters.end() && !(found->second.Params == params))
			{
				state.emplace();
				found->second.Character->SaveState(*state);
				stepped = found->second.Stepped;
				RemoveCharacter(entity);
				found = Characters.end();
			}
			if (found == Characters.end())
			{
				CharacterRecord record;
				record.Params = params;
				record.Position = position;
				record.InnerBody = AllocateBodyId();
				record.CharacterIndex = CharacterIds.Allocate();
				if (record.InnerBody.GetIndex() >= Setup.Settings.MaxBodies)
				{
					Report(world, entity, "no room for another body: raise Physics.MaxBodies");
					ReleaseBodyId(record.InnerBody);
					CharacterIds.Release(record.CharacterIndex);
					continue;
				}
				MakeCharacter(entity, record, position);
				if (state)
				{
					state->Rewind();
					record.Character->RestoreState(*state);
					record.Character->SetPosition(ToJolt(position));
					record.Stepped = stepped;
				}
				Characters.emplace(entity, std::move(record));
				continue;
			}
			CharacterRecord& record = found->second;
			if (position != record.Position)
			{
				record.Position = position;
				record.Character->SetPosition(ToJolt(position));
			}
		}
	}

	void PhysicsWorld::Impl::UpdateCharacters(World& world, float deltaTime)
	{
		for (auto& [uuid, record] : Characters)
		{
			Entity entity = world.TryGetEntity(uuid);
			auto& component = entity.GetComponent<CharacterControllerComponent>();
			JPH::CharacterVirtual& character = *record.Character;

			glm::vec3 desired = component.DesiredVelocity;
			glm::vec3 current = component.Velocity;
			if (!IsUsablePosition(desired) || !IsUsablePosition(current))
			{
				Report(world, uuid, "its velocity is not finite or too large");
				desired = IsUsablePosition(desired) ? desired : glm::vec3(0.0f);
				current = IsUsablePosition(current) ? current : glm::vec3(0.0f);
			}

			character.UpdateGroundVelocity();
			const glm::vec3 ground = ToGlm(character.GetGroundVelocity());
			const bool grounded = record.Stepped
				&& character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround
				&& current.y - ground.y <= 0.1f;
			const glm::vec3 gravity = Gravity * Sanitize(component.GravityFactor, -100.0f, 100.0f, 1.0f);
			const bool weightless = gravity == glm::vec3(0.0f);
			glm::vec3 velocity(desired.x, current.y, desired.z);
			if (character.GetGroundState() == JPH::CharacterBase::EGroundState::OnSteepGround && current.y < 0.0f)
			{
				// It slides: the slope turned a part of its fall into a horizontal motion, which gameplay's replaces.
				// The fall that makes this motion again goes on, or it would creep down at a constant speed.
				const float up = character.GetGroundNormal().GetY();
				velocity.y = std::max(
					current.y / std::max(1.0f - up * up, 1.0e-3f),
					std::min(character.GetLinearVelocity().GetY(), current.y));
			}
			if (weightless)
			{
				velocity = desired;
			}
			else if (grounded)
			{
				velocity = ground + glm::vec3(desired.x, std::max(desired.y, 0.0f), desired.z);
			}
			velocity = LimitSpeed(velocity + gravity * deltaTime);
			// No walking up what is too steep.
			velocity = ToGlm(character.CancelVelocityTowardsSteepSlopes(ToJolt(velocity)));
			character.SetLinearVelocity(ToJolt(velocity));

			const JPH::Vec3 before = character.GetPosition();
			JPH::CharacterVirtual::ExtendedUpdateSettings settings;
			settings.mStickToFloorStepDown = JPH::Vec3(0.0f, weightless ? 0.0f : -record.Params.StepHeight, 0.0f);
			settings.mWalkStairsStepUp = JPH::Vec3(0.0f, record.Params.StepHeight, 0.0f);
			const JPH::ObjectLayer layer = MakeObjectLayer(record.Params.Layer, true);
			character.ExtendedUpdate(
				deltaTime, ToJolt(gravity), settings, System->GetDefaultBroadPhaseLayerFilter(layer),
				System->GetDefaultLayerFilter(layer), NotJointedFilter(*Jointed, record.InnerBody), {}, *Allocator);
			record.Stepped = true;

			const bool onGround = character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
			const glm::vec3 moved = ToGlm(character.GetPosition() - before) / deltaTime;
			// The velocity says how it really moved (a wall stops it). Vertically the requested velocity goes on,
			// unless a floor or ceiling stopped it: a step it climbed must not throw it into the air.
			glm::vec3 result(moved.x, velocity.y, moved.z);
			if (onGround && !weightless)
			{
				result.y = character.GetGroundVelocity().GetY();
			}
			else if (velocity.y < 0.0f)
			{
				result.y = std::max(velocity.y, std::min(moved.y, 0.0f));
			}
			else
			{
				result.y = std::min(velocity.y, std::max(moved.y, 0.0f));
			}
			component.Velocity = LimitSpeed(result);
			component.IsGrounded = onGround;
			component.GroundNormal = character.GetGroundState() == JPH::CharacterBase::EGroundState::InAir
				? glm::vec3(0.0f)
				: ToGlm(character.GetGroundNormal());
			const JPH::BodyID groundBody = character.GetGroundBodyID();
			component.GroundEntity =
				character.GetGroundState() == JPH::CharacterBase::EGroundState::InAir || groundBody.IsInvalid()
				? UUID()
				: UUID(Bodies_().GetUserData(groundBody));

			if (auto* transform = entity.TryGetComponent<TransformComponent>())
			{
				const SpaceToWorld parent = ComputeSpace(world, world.GetParent(entity));
				const glm::vec3 position = ToGlm(character.GetPosition());
				const glm::vec3 local = glm::vec3(glm::inverse(parent.Matrix) * glm::vec4(position, 1.0f));
				if (IsUsablePosition(local))
				{
					transform->Translation = local;
					record.Position = parent.Child(*transform).GetPose().Position;
				}
			}
		}
	}
}
