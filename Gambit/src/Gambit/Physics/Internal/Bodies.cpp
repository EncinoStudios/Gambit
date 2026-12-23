#include "gbpch.h"

#include <Jolt/Jolt.h>

#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Physics/Internal/JoltConversions.h"
#include "Gambit/Physics/Internal/PhysicsWorldImpl.h"

#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>

// Rigid bodies: made, changed and removed to match the components, and their results written back.

namespace Gambit
{
	namespace
	{
		constexpr float MinBodyMass = 0.001f;
		constexpr float MaxBodyMass = 1.0e9f;
		// A kinematic body that would need to be faster than this to get somewhere in one tick is placed there instead.
		constexpr float MaxDrivenSpeed = 500.0f;
		constexpr float MaxScale = 10000.0f;

		// The most a tick's forces and impulses change a speed by (m/s or rad/s). Far beyond the speeds that Jolt
		// allows a body, which it clamps the result to, and far below where the squares in that clamp overflow (D-111).
		constexpr double MaxSpeedChange = 1.0e6;

		// Jolt asserts on a new body that is faster than its limits (it clamps everywhere else). A little below them,
		// so that rounding cannot put the result above.
		[[nodiscard]] glm::vec3 LimitTo(const glm::vec3& velocity, float limit)
		{
			const float speed = glm::length(velocity);
			return speed > limit * 0.999f ? velocity * (limit * 0.999f / speed) : velocity;
		}

		[[nodiscard]] float Sanitize(float value, float minimum, float maximum, float fallback)
		{
			return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
		}

		[[nodiscard]] JPH::EMotionType ToMotionType(BodyType type)
		{
			switch (type)
			{
				case BodyType::Static:
					return JPH::EMotionType::Static;
				case BodyType::Dynamic:
					return JPH::EMotionType::Dynamic;
				case BodyType::Kinematic:
					return JPH::EMotionType::Kinematic;
			}
			return JPH::EMotionType::Static;
		}

		[[nodiscard]] JPH::EMotionQuality ToQuality(MotionQuality quality)
		{
			return quality == MotionQuality::LinearCast ? JPH::EMotionQuality::LinearCast
														: JPH::EMotionQuality::Discrete;
		}

		[[nodiscard]] uint8_t ToDofs(const AxisFlags& translation, const AxisFlags& rotation)
		{
			const std::array<bool, 6> locked = { translation.X, translation.Y, translation.Z,
				                                 rotation.X,    rotation.Y,    rotation.Z };
			uint8_t dofs = 0;
			for (size_t bit = 0; bit < locked.size(); ++bit)
			{
				dofs = static_cast<uint8_t>(dofs | (locked[bit] ? 0u : 1u << bit));
			}
			return dofs;
		}

		// The moment about the axis of a needle (or of two weights far apart) is so much smaller than the others that
		// it drowns in the rounding of the tensor: Jolt then finds one that is far off or negative, and the body turns
		// against a push. Such a tensor gets as much more about every axis as makes the smallest moment a thousandth of
		// the largest, which Jolt finds to its own tolerance. One without products of inertia (a beam along an axis)
		// has nothing to find, and is exact.
		void Condition(JPH::Mat44& inertia)
		{
			constexpr double SmallestShare = 1.0e-3;
			const double xx = inertia(0, 0);
			const double yy = inertia(1, 1);
			const double zz = inertia(2, 2);
			const double xy = inertia(0, 1);
			const double xz = inertia(0, 2);
			const double yz = inertia(1, 2);
			if (xy == 0.0 && xz == 0.0 && yz == 0.0)
			{
				return;
			}
			// From the invariants of the tensor: at least the largest moment, and at most the smallest.
			const double largest = (xx + yy + zz) * 0.5;
			const double minors = xx * yy - xy * xy + xx * zz - xz * xz + yy * zz - yz * yz;
			const double determinant = xx * (yy * zz - yz * yz) - xy * (xy * zz - yz * xz) + xz * (xy * yz - yy * xz);
			const double smallest = minors > 0.0 ? determinant / minors : 0.0;
			const double missing = largest * SmallestShare - smallest;
			if (missing > 0.0)
			{
				for (JPH::uint axis = 0; axis < 3; ++axis)
				{
					inertia(axis, axis) += static_cast<float>(missing);
				}
			}
		}

		// Mass and inertia from the shape, scaled to the asked mass. Kinematic bodies are never pushed: any sensible
		// values do (mesh shapes have none of their own).
		[[nodiscard]] JPH::MassProperties MassOf(const BodyParams& params, const JPH::Shape& shape)
		{
			JPH::MassProperties mass;
			if (params.Type != BodyType::Dynamic)
			{
				mass.mMass = 1.0f;
				mass.mInertia = JPH::Mat44::sIdentity();
				return mass;
			}
			mass = shape.GetMassProperties();
			const float wanted = params.Mass > 0.0f ? params.Mass : std::max(mass.mMass, MinBodyMass);
			mass.ScaleToMass(wanted);
			Condition(mass.mInertia);
			return mass;
		}

		[[nodiscard]] BodyParams ParamsOf(const RigidBodyComponent& settings)
		{
			BodyParams params;
			params.Type = settings.Type;
			params.Quality = settings.Quality;
			params.Mass = Sanitize(settings.Mass, 0.0f, MaxBodyMass, 0.0f);
			if (params.Mass > 0.0f)
			{
				params.Mass = std::max(params.Mass, MinBodyMass);
			}
			params.LinearDamping = Sanitize(settings.LinearDamping, 0.0f, 100.0f, 0.05f);
			params.AngularDamping = Sanitize(settings.AngularDamping, 0.0f, 100.0f, 0.05f);
			params.GravityFactor = Sanitize(settings.GravityFactor, -100.0f, 100.0f, 1.0f);
			params.Friction = Sanitize(settings.Friction, 0.0f, 100.0f, 0.5f);
			params.Restitution = Sanitize(settings.Restitution, 0.0f, 1.0f, 0.0f);
			params.IsSensor = settings.IsSensor;
			params.AllowSleeping = settings.AllowSleeping;
			params.AllowedDofs = ToDofs(settings.LockTranslation, settings.LockRotation);
			return params;
		}
	}

	JPH::BodyID PhysicsWorld::Impl::AllocateBodyId()
	{
		const uint32_t index = BodyIds.Allocate();
		return JPH::BodyID(index, BodyIds.GetSequence(index));
	}

	void PhysicsWorld::Impl::ReleaseBodyId(JPH::BodyID id)
	{
		BodyIds.Release(id.GetIndex());
	}

	JPH::BodyID PhysicsWorld::Impl::FindBody(UUID entity) const
	{
		if (const auto body = Records.find(entity); body != Records.end())
		{
			return body->second.Id;
		}
		if (const auto character = Characters.find(entity); character != Characters.end())
		{
			return character->second.InnerBody;
		}
		return {};
	}

	// Jolt does not wake the sleepers on a body that moves or goes: they would stay where they are, in the air.
	void PhysicsWorld::Impl::WakeAround(const JPH::BodyID& id)
	{
		const JPH::BodyLockRead lock(System->GetBodyLockInterfaceNoLock(), id);
		if (lock.Succeeded())
		{
			JPH::AABox bounds = lock.GetBody().GetWorldSpaceBounds();
			bounds.ExpandBy(JPH::Vec3::sReplicate(0.1f));
			Wakes.push_back(bounds);
		}
	}

	void PhysicsWorld::Impl::FlushWakes()
	{
		const std::vector<JPH::AABox> wakes = std::exchange(Wakes, {});
		const bool anyAsleep = !wakes.empty() && std::ranges::any_of(Records, [this](const auto& entry) {
			return entry.second.Params.Type != BodyType::Static && !Bodies_().IsActive(entry.second.Id);
		});
		if (!anyAsleep)
		{
			return; // a level that has just been loaded: thousands of new bodies and nobody to wake
		}
		std::vector<JPH::BodyID> woken;
		for (const JPH::AABox& bounds : wakes)
		{
			JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> found;
			BroadPhaseView->CollideAABox(bounds, found, {}, {});
			woken.insert(woken.end(), found.mHits.begin(), found.mHits.end());
		}
		std::ranges::sort(woken, {}, [](const JPH::BodyID& id) { return id.GetIndex(); });
		woken.erase(std::unique(woken.begin(), woken.end()), woken.end());
		Bodies_().ActivateBodies(woken.data(), static_cast<int>(woken.size()));
	}

	// All at once: the broad phase builds a balanced tree of them, instead of one that is as deep as they are many.
	void PhysicsWorld::Impl::AddNewBodies()
	{
		std::vector<JPH::BodyID> added = std::exchange(NewBodies, {});
		if (added.empty())
		{
			return;
		}
		std::vector<JPH::BodyID> sorted = added; // Jolt reorders them
		const auto count = static_cast<int>(added.size());
		const JPH::BodyInterface::AddState state = Bodies_().AddBodiesPrepare(sorted.data(), count);
		Bodies_().AddBodiesFinalize(sorted.data(), count, state, JPH::EActivation::DontActivate);
		Bodies_().ActivateBodies(added.data(), count); // passes over static ones
	}

	void PhysicsWorld::Impl::MakeBody(
		UUID entity, BodyRecord& record, const Pose& pose, const glm::vec3& linearVelocity,
		const glm::vec3& angularVelocity)
	{
		const BodyParams& params = record.Params;
		const bool moving = params.Type != BodyType::Static;
		JPH::BodyCreationSettings settings(
			record.Shape.GetPtr(), ToJolt(pose.Position), ToJolt(pose.Rotation), ToMotionType(params.Type),
			MakeObjectLayer(params.Layer, moving));
		settings.mUserData = entity.GetValue();
		settings.mIsSensor = params.IsSensor;
		settings.mFriction = params.Friction;
		settings.mRestitution = params.Restitution;
		settings.mGravityFactor = params.GravityFactor;
		settings.mLinearDamping = params.LinearDamping;
		settings.mAngularDamping = params.AngularDamping;
		settings.mAllowSleeping = params.AllowSleeping;
		settings.mMotionQuality = ToQuality(params.Quality);
		if (moving)
		{
			settings.mAllowedDOFs = static_cast<JPH::EAllowedDOFs>(params.AllowedDofs);
			settings.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
			settings.mMassPropertiesOverride = MassOf(params, *record.Shape);
			settings.mLinearVelocity = ToJolt(LimitTo(linearVelocity, settings.mMaxLinearVelocity));
			settings.mAngularVelocity = ToJolt(LimitTo(angularVelocity, settings.mMaxAngularVelocity));
		}
		if (record.Id.IsInvalid())
		{
			record.Id = AllocateBodyId();
		}
		const JPH::Body* body = Bodies_().CreateBodyWithID(record.Id, settings);
		GB_CORE_VERIFY(body != nullptr, "a body id is in use or out of range");
		NewBodies.push_back(record.Id);
	}

	void PhysicsWorld::Impl::RemoveBody(UUID entity)
	{
		const auto found = Records.find(entity);
		if (found == Records.end())
		{
			return;
		}
		RemoveJointsOf(entity);
		const JPH::BodyID id = found->second.Id;
		WakeAround(id);
		Bodies_().RemoveBody(id);
		Bodies_().DestroyBody(id);
		ReleaseBodyId(id);
		Records.erase(found);
	}

	void PhysicsWorld::Impl::SyncBodies(World& world, bool rebuilt, float deltaTime)
	{
		if (rebuilt)
		{
			// Removals first, so that their ids are free for what is new; from the highest id down, because Jolt then
			// finds the lowest free one at once.
			std::vector<std::pair<uint32_t, UUID>> gone;
			size_t source = 0;
			for (const auto& [entity, record] : Records)
			{
				while (source < Sources.GetCount() && Sources.GetEntity(source) < entity)
				{
					++source;
				}
				if (source == Sources.GetCount() || Sources.GetEntity(source) != entity)
				{
					gone.emplace_back(record.Id.GetIndex(), entity);
				}
			}
			std::ranges::sort(gone, std::greater());
			for (const auto& [index, entity] : gone)
			{
				RemoveBody(entity);
			}
			std::erase_if(
				Failed, [this](const auto& failed) { return Sources.Find(failed.first) == Sources.GetCount(); });
		}
		const std::set<UUID> unsettled = std::exchange(Unsettled, {});
		for (size_t source = 0; source < Sources.GetCount(); ++source)
		{
			if (Sources.HasChanged(source) || unsettled.contains(Sources.GetEntity(source)))
			{
				SyncBody(world, source, deltaTime);
			}
		}
		AddNewBodies();
		FlushWakes();
	}

	void PhysicsWorld::Impl::SyncBody(World& world, size_t source, float deltaTime)
	{
		const UUID entity = Sources.GetEntity(source);
		const BodyDescription wanted = Sources.Describe(source);
		const Pose& pose = wanted.World;
		const auto isUsableScale = [](const ColliderInput& collider) {
			const glm::vec3 size = glm::abs(collider.Scale);
			return IsFinite(size) && std::max({ size.x, size.y, size.z }) <= MaxScale;
		};
		if (!IsUsablePosition(pose.Position) || !std::ranges::all_of(wanted.Colliders, isUsableScale))
		{
			Report(world, entity, "its Transform is not finite or too large");
			RemoveBody(entity);
			return;
		}
		const RigidBodyComponent& component = wanted.Settings;
		BodyParams params = ParamsOf(component);
		if (const std::optional<uint32_t> layer = FindLayerIndex(component.Layer))
		{
			params.Layer = *layer;
		}
		else
		{
			Report(world, entity, std::format("unknown collision layer '{}': uses the first", component.Layer));
		}
		if (params.Type == BodyType::Dynamic && params.AllowedDofs == 0)
		{
			Report(world, entity, "every axis of a dynamic body is locked: it does not move");
			params.AllowedDofs = static_cast<uint8_t>(JPH::EAllowedDOFs::All);
			params.Type = BodyType::Kinematic;
		}
		const bool hasMesh =
			std::ranges::any_of(wanted.Colliders, [](const ColliderInput& c) { return c.Kind == ColliderKind::Mesh; });
		if (params.Type == BodyType::Dynamic && hasMesh)
		{
			Report(world, entity, "a mesh collider cannot be dynamic: the body is kinematic");
			params.Type = BodyType::Kinematic;
		}

		const uint64_t shapeHash = HashColliders(wanted.Colliders);
		auto found = Records.find(entity);
		if (found != Records.end() && found->second.Params.Type != params.Type)
		{
			RemoveBody(entity);
			found = Records.end();
		}
		if (found == Records.end() && BodyIds.GetNext() >= Setup.Settings.MaxBodies)
		{
			Report(world, entity, "no room for another body: raise Physics.MaxBodies");
			Unsettled.insert(entity); // there may be room later
			return;
		}

		JPH::ShapeRefC shape;
		if (found == Records.end() || found->second.ShapeHash != shapeHash)
		{
			if (const auto failed = Failed.find(entity); failed != Failed.end() && failed->second == shapeHash)
			{
				return; // already tried, and reported
			}
			Result<JPH::ShapeRefC> built = BuildShape(wanted.Colliders, Setup.Assets);
			if (!built)
			{
				Report(world, entity, built.GetError().Message);
				Failed[entity] = shapeHash;
				RemoveBody(entity);
				return;
			}
			Failed.erase(entity);
			shape = *built;
		}

		Entity target = world.TryGetEntity(entity);
		auto* settings = target.TryGetComponent<RigidBodyComponent>();
		const glm::vec3 linear = component.LinearVelocity;
		const glm::vec3 angular = component.AngularVelocity;
		const bool velocityUsable = IsUsablePosition(linear) && IsUsablePosition(angular);
		if (!velocityUsable)
		{
			Report(world, entity, "its velocity is not finite or too large");
		}

		if (found == Records.end())
		{
			BodyRecord record;
			record.Params = params;
			record.Shape = shape;
			record.ShapeHash = shapeHash;
			record.Components = pose;
			record.Body = pose;
			record.LinearVelocity = velocityUsable ? linear : glm::vec3(0.0f);
			record.AngularVelocity = velocityUsable ? angular : glm::vec3(0.0f);
			MakeBody(entity, record, pose, record.LinearVelocity, record.AngularVelocity);
			WakeAround(record.Id);
			Records.emplace(entity, std::move(record));
			return;
		}

		BodyRecord& record = found->second;
		const bool moving = record.Params.Type != BodyType::Static;
		if (shape != nullptr)
		{
			WakeAround(record.Id);
			record.Shape = shape;
			record.ShapeHash = shapeHash;
			Bodies_().SetShape(record.Id, shape.GetPtr(), false, JPH::EActivation::DontActivate);
		}
		if (shape != nullptr || !(record.Params == params))
		{
			record.Params = params;
			ApplyParams(record);
			if (moving)
			{
				Bodies_().ActivateBody(record.Id);
			}
			WakeAround(record.Id);
			if (shape != nullptr)
			{
				RemoveJointsOf(entity); // their anchors are relative to the old centre of mass
			}
		}

		// A kinematic body that was driven here by its Transform stops again.
		const bool velocityChanged =
			velocityUsable && (linear != record.LinearVelocity || angular != record.AngularVelocity);
		if (record.Driven && !velocityChanged && settings != nullptr)
		{
			settings->LinearVelocity = record.AuthoredLinearVelocity;
			settings->AngularVelocity = record.AuthoredAngularVelocity;
			record.LinearVelocity = record.AuthoredLinearVelocity;
			record.AngularVelocity = record.AuthoredAngularVelocity;
			Bodies_().SetLinearAndAngularVelocity(
				record.Id, ToJolt(record.LinearVelocity), ToJolt(record.AngularVelocity));
		}
		record.Driven = false;
		if (!velocityUsable && settings != nullptr)
		{
			settings->LinearVelocity = record.LinearVelocity;
			settings->AngularVelocity = record.AngularVelocity;
		}

		if (!(pose == record.Components))
		{
			record.Components = pose;
			const float distance = glm::distance(pose.Position, record.Body.Position);
			if (record.Params.Type == BodyType::Kinematic && deltaTime > 0.0f && distance <= MaxDrivenSpeed * deltaTime)
			{
				record.AuthoredLinearVelocity = velocityChanged ? linear : record.LinearVelocity;
				record.AuthoredAngularVelocity = velocityChanged ? angular : record.AngularVelocity;
				record.Driven = true;
				Unsettled.insert(entity); // to stop it
				Bodies_().MoveKinematic(record.Id, ToJolt(pose.Position), ToJolt(pose.Rotation), deltaTime);
				record.Body = pose;
				return;
			}
			// Placed: a dynamic body keeps its velocity, whatever rests on a static one wakes.
			if (!moving)
			{
				WakeAround(record.Id);
			}
			Bodies_().SetPositionAndRotation(
				record.Id, ToJolt(pose.Position), ToJolt(pose.Rotation),
				moving ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
			record.Body = pose;
			WakeAround(record.Id);
		}
		if (velocityChanged && moving)
		{
			record.LinearVelocity = linear;
			record.AngularVelocity = angular;
			Bodies_().SetLinearAndAngularVelocity(record.Id, ToJolt(linear), ToJolt(angular));
			if (linear != glm::vec3(0.0f) || angular != glm::vec3(0.0f))
			{
				Bodies_().ActivateBody(record.Id);
			}
		}
	}

	// The same values as MakeBody sets, on a body that exists.
	void PhysicsWorld::Impl::ApplyParams(const BodyRecord& record)
	{
		const BodyParams& params = record.Params;
		const bool moving = params.Type != BodyType::Static;
		Bodies_().SetObjectLayer(record.Id, MakeObjectLayer(params.Layer, moving));
		Bodies_().SetFriction(record.Id, params.Friction);
		Bodies_().SetRestitution(record.Id, params.Restitution);
		if (moving)
		{
			Bodies_().SetMotionQuality(record.Id, ToQuality(params.Quality));
		}
		const JPH::BodyLockWrite lock(System->GetBodyLockInterfaceNoLock(), record.Id);
		if (!lock.Succeeded())
		{
			return;
		}
		JPH::Body& body = lock.GetBody();
		body.SetIsSensor(params.IsSensor);
		if (moving)
		{
			JPH::MotionProperties& motion = *body.GetMotionProperties();
			motion.SetGravityFactor(params.GravityFactor);
			motion.SetLinearDamping(params.LinearDamping);
			motion.SetAngularDamping(params.AngularDamping);
			motion.SetMassProperties(static_cast<JPH::EAllowedDOFs>(params.AllowedDofs), MassOf(params, *record.Shape));
			body.SetAllowSleeping(params.AllowSleeping);
			// An axis locked now must not keep the velocity it had.
			body.SetLinearVelocityClamped(body.GetLinearVelocity());
			body.SetAngularVelocityClamped(body.GetAngularVelocity());
		}
	}

	void PhysicsWorld::Impl::ApplyCommands(float deltaTime)
	{
		// Summed per body first, in double precision, so that opposite forces of any size cancel out.
		struct Sum
		{
			glm::dvec3 Force{ 0.0 };
			glm::dvec3 Torque{ 0.0 };
			glm::dvec3 Impulse{ 0.0 };
			glm::dvec3 AngularImpulse{ 0.0 };
		};
		std::map<UUID, Sum> sums;
		for (const PhysicsCommands::Command& command : Commands.GetPending())
		{
			const auto found = Records.find(command.Entity);
			if (found == Records.end() || found->second.Params.Type != BodyType::Dynamic)
			{
				continue; // only dynamic bodies are moved by forces
			}
			Sum& sum = sums[command.Entity];
			const glm::dvec3 value(command.Value);
			glm::dvec3 arm(0.0);
			if (command.Point)
			{
				arm =
					glm::dvec3(*command.Point) - glm::dvec3(ToGlm(Bodies_().GetCenterOfMassPosition(found->second.Id)));
			}
			switch (command.Type)
			{
				case PhysicsCommands::Kind::Force:
					sum.Force += value;
					sum.Torque += glm::cross(arm, value);
					break;
				case PhysicsCommands::Kind::Impulse:
					sum.Impulse += value;
					sum.AngularImpulse += glm::cross(arm, value);
					break;
				case PhysicsCommands::Kind::Torque:
					sum.Torque += value;
					break;
				case PhysicsCommands::Kind::AngularImpulse:
					sum.AngularImpulse += value;
					break;
			}
		}
		Commands.Clear();

		const JPH::BodyLockInterface& locks = System->GetBodyLockInterfaceNoLock();
		for (const auto& [entity, sum] : sums)
		{
			const BodyRecord& record = Records.at(entity);
			JPH::Body& body = *locks.TryGetBody(record.Id);
			// What pushes along a locked axis has no effect, and no say in the limit below either.
			const auto unlocked = [&record](const glm::dvec3& value, uint32_t firstAxis) {
				glm::dvec3 result(0.0);
				for (uint32_t axis = 0; axis < 3; ++axis)
				{
					if (((record.Params.AllowedDofs >> (firstAxis + axis)) & 1u) != 0)
					{
						result[static_cast<glm::length_t>(axis)] = value[static_cast<glm::length_t>(axis)];
					}
				}
				return result;
			};
			const auto limited = [](const glm::dvec3& value, const glm::dvec3& change) {
				const double speed = glm::length(change);
				return ToJolt(glm::vec3(speed > MaxSpeedChange ? value * (MaxSpeedChange / speed) : value));
			};
			const double inverseMass = body.GetMotionProperties()->GetInverseMass();
			const JPH::Mat44 inverseInertia = body.GetInverseInertia();
			const auto turn = [&inverseInertia](const glm::dvec3& moment) {
				return glm::dvec3(ToGlm(inverseInertia.GetColumn3(0))) * moment.x
					+ glm::dvec3(ToGlm(inverseInertia.GetColumn3(1))) * moment.y
					+ glm::dvec3(ToGlm(inverseInertia.GetColumn3(2))) * moment.z;
			};
			const glm::dvec3 speed = unlocked(sum.Impulse, 0) * inverseMass;
			const glm::dvec3 spin = turn(unlocked(sum.AngularImpulse, 3));
			const glm::dvec3 force = unlocked(sum.Force, 0);
			const glm::dvec3 torque = unlocked(sum.Torque, 3);
			body.SetLinearVelocityClamped(body.GetLinearVelocity() + limited(speed, speed));
			body.SetAngularVelocityClamped(body.GetAngularVelocity() + limited(spin, spin));
			body.AddForce(limited(force, force * (inverseMass * deltaTime)));
			body.AddTorque(limited(torque, turn(torque) * static_cast<double>(deltaTime)));
			Bodies_().ActivateBody(record.Id);
		}
	}

	void PhysicsWorld::Impl::CollectActive(std::vector<UUID>& active) const
	{
		const JPH::BodyID* ids = System->GetActiveBodiesUnsafe(JPH::EBodyType::RigidBody);
		const uint32_t count = System->GetNumActiveBodies(JPH::EBodyType::RigidBody);
		for (uint32_t index = 0; index < count; ++index)
		{
			active.emplace_back(System->GetBodyInterfaceNoLock().GetUserData(ids[index]));
		}
	}

	void PhysicsWorld::Impl::WriteBackBodies(World& world, const std::vector<UUID>& moved)
	{
		// What sleeps has not moved, except in relation to a body above it.
		std::vector<size_t> sources;
		for (const UUID entity : moved)
		{
			if (const size_t source = Sources.Find(entity); source != Sources.GetCount()) // not that of a character
			{
				sources.push_back(source);
			}
		}
		for (size_t source = 0; source < Sources.GetCount(); ++source)
		{
			if (Sources.IsNested(source))
			{
				sources.push_back(source);
			}
		}
		// Parents before their children, so that a child is placed relative to where its parent is now.
		std::ranges::sort(sources, {}, [this](size_t source) { return Sources.GetRank(source); });
		sources.erase(std::unique(sources.begin(), sources.end()), sources.end());

		for (const size_t source : sources)
		{
			const auto found = Records.find(Sources.GetEntity(source));
			if (found == Records.end() || found->second.Params.Type == BodyType::Static)
			{
				continue;
			}
			WriteBackBody(world, source, found->second);
		}
	}

	void PhysicsWorld::Impl::WriteBackBody(World& world, size_t source, BodyRecord& record)
	{
		Entity entity(Sources.GetHandle(source), &world);
		auto* settings = entity.TryGetComponent<RigidBodyComponent>();
		auto* transform = entity.TryGetComponent<TransformComponent>();
		JPH::RVec3 position;
		JPH::Quat rotation;
		Bodies_().GetPositionAndRotation(record.Id, position, rotation);
		const Pose body{ ToGlm(position), ToGlm(rotation) };
		const glm::vec3 linear = ToGlm(Bodies_().GetLinearVelocity(record.Id));
		const glm::vec3 angular = ToGlm(Bodies_().GetAngularVelocity(record.Id));
		if (settings != nullptr && (record.Params.Type == BodyType::Dynamic || record.Driven))
		{
			settings->LinearVelocity = linear;
			settings->AngularVelocity = angular;
			record.LinearVelocity = linear;
			record.AngularVelocity = angular;
		}
		// A driven kinematic body is where its Transform asked; one that stands still follows its parent.
		const bool stands = linear == glm::vec3(0.0f) && angular == glm::vec3(0.0f);
		if (transform == nullptr || (record.Params.Type == BodyType::Kinematic && (record.Driven || stands)))
		{
			record.Body = body;
			return;
		}
		const SpaceToWorld parent = ComputeSpace(world, world.GetParent(entity));
		if (body == record.Body && parent.Child(*transform).GetPose() == record.Components
		    && record.Params.Type == BodyType::Dynamic)
		{
			Sources.Accept(world, source);
			return; // asleep, under a parent that did not move
		}
		if (!IsUsablePosition(body.Position))
		{
			Report(world, entity.GetUUID(), "the simulation threw the body out of the world");
			return;
		}
		const glm::vec3 local = glm::vec3(glm::inverse(parent.Matrix) * glm::vec4(body.Position, 1.0f));
		if (!IsFinite(local))
		{
			Report(world, entity.GetUUID(), "its parent's Transform cannot be inverted: it is not moved");
			return;
		}
		transform->Translation = local;
		transform->Rotation = glm::normalize(glm::conjugate(parent.Rotation) * body.Rotation);
		record.Body = body;
		record.Components = parent.Child(*transform).GetPose();
		Sources.Accept(world, source);
	}
}
