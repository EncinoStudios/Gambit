#include "gbpch.h"

#include "Gambit/Physics/PhysicsWorld.h"

#include <Jolt/Jolt.h>

#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Physics/Internal/JoltConversions.h"
#include "Gambit/Physics/Internal/PhysicsWorldImpl.h"

#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/StateRecorderImpl.h>

#include <thread>

namespace Gambit
{
	namespace
	{
		constexpr size_t MaxProblems = 100; // the first ones: later ones are often their consequences
		constexpr int32_t MaxWorkerThreads = 16;
		constexpr int32_t AutomaticWorkerLimit = 4;
		constexpr size_t TempAllocatorBytes = 16 * 1024 * 1024; // beyond it Jolt's fallback allocates

		[[nodiscard]] int32_t WorkerCount(int32_t requested)
		{
			if (requested >= 0)
			{
				return std::min(requested, MaxWorkerThreads);
			}
			const auto hardware = static_cast<int32_t>(std::thread::hardware_concurrency());
			return std::clamp(hardware - 1, 0, AutomaticWorkerLimit);
		}

		[[nodiscard]] bool IsValidGravity(const glm::vec3& gravity)
		{
			PhysicsSettings settings;
			settings.Gravity = gravity;
			return ValidatePhysicsSettings(settings).HasValue();
		}
	}

	bool IsFinite(const glm::vec3& value)
	{
		return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
	}

	bool IsUsablePosition(const glm::vec3& value)
	{
		return IsFinite(value)
			&& std::max({ std::abs(value.x), std::abs(value.y), std::abs(value.z) }) <= MaxCoordinate;
	}

	// ---- Commands ----

	bool PhysicsCommands::Add(Kind kind, UUID entity, const glm::vec3& value, std::optional<glm::vec3> point)
	{
		if (m_Commands.size() >= MaxCommands || !IsFinite(value) || (point.has_value() && !IsUsablePosition(*point)))
		{
			return false;
		}
		m_Commands.push_back({ kind, entity, value, point });
		return true;
	}

	bool PhysicsCommands::AddForce(UUID entity, const glm::vec3& force, std::optional<glm::vec3> point)
	{
		return Add(Kind::Force, entity, force, point);
	}

	bool PhysicsCommands::AddImpulse(UUID entity, const glm::vec3& impulse, std::optional<glm::vec3> point)
	{
		return Add(Kind::Impulse, entity, impulse, point);
	}

	bool PhysicsCommands::AddTorque(UUID entity, const glm::vec3& torque)
	{
		return Add(Kind::Torque, entity, torque, std::nullopt);
	}

	bool PhysicsCommands::AddAngularImpulse(UUID entity, const glm::vec3& impulse)
	{
		return Add(Kind::AngularImpulse, entity, impulse, std::nullopt);
	}

	// ---- Impl ----

	PhysicsWorld::Impl::Impl(const PhysicsSetup& setup)
		: Runtime(JoltRuntime::Acquire()),
		  Setup(setup),
		  Matrix(setup.Settings),
		  PairFilter(Matrix),
		  Gravity(setup.Settings.Gravity)
	{}

	PhysicsWorld::Impl::~Impl()
	{
		Clear();
	}

	void PhysicsWorld::Impl::EnsureSystem()
	{
		if (System != nullptr)
		{
			return;
		}
		const PhysicsSettings& settings = Setup.Settings;
		Allocator = CreateScope<JPH::TempAllocatorImplWithMallocFallback>(static_cast<JPH::uint>(TempAllocatorBytes));
		const int32_t workers = WorkerCount(Setup.WorkerThreads);
		if (workers == 0)
		{
			Jobs = CreateScope<JPH::JobSystemSingleThreaded>(JPH::cMaxPhysicsJobs);
		}
		else
		{
			Jobs = CreateScope<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, workers);
		}
		System = CreateScope<JPH::PhysicsSystem>();
		System->Init(
			settings.MaxBodies, 0, settings.MaxBodyPairs, settings.MaxContactConstraints, BroadPhase,
			ObjectVsBroadPhase, PairFilter);
		System->SetGravity(ToJolt(Gravity));
		System->SetContactListener(&Listener);
		// Characters ask the locking query object of the system, which nothing else in Jolt uses, and take no other.
		BroadPhaseView =
			CreateScope<ExactBroadPhase>(System->GetBroadPhaseQuery(), System->GetBodyLockInterfaceNoLock());
		Queries.Init(const_cast<JPH::BodyLockInterfaceNoLock&>(System->GetBodyLockInterfaceNoLock()), *BroadPhaseView);
		const_cast<JPH::NarrowPhaseQuery&>(System->GetNarrowPhaseQuery())
			.Init(const_cast<JPH::BodyLockInterfaceLocking&>(System->GetBodyLockInterface()), *BroadPhaseView);
	}

	void PhysicsWorld::Impl::Report(Gambit::World& world, UUID entity, const std::string& problem)
	{
		if (Problems.size() >= MaxProblems || !Reported.emplace(entity, problem).second)
		{
			return;
		}
		std::string message = std::format("Physics: {}", problem);
		if (const Entity found = world.TryGetEntity(entity); found)
		{
			message = std::format("Physics: '{}' ({}): {}", found.GetName(), entity.ToString(), problem);
		}
		GB_CORE_ERROR("{}", message);
		Problems.push_back(std::move(message));
		if (Problems.size() == MaxProblems)
		{
			GB_CORE_ERROR("Physics: further problems of this world are not reported");
		}
	}

	std::optional<uint32_t> PhysicsWorld::Impl::FindLayerIndex(std::string_view name) const
	{
		const std::vector<std::string>& layers = Setup.Settings.Layers;
		const auto found = std::ranges::find(layers, name);
		if (found == layers.end())
		{
			return std::nullopt;
		}
		return static_cast<uint32_t>(found - layers.begin());
	}

	void PhysicsWorld::Impl::Clear()
	{
		if (System != nullptr)
		{
			while (!Joints.empty())
			{
				RemoveJoint(Joints.size() - 1);
			}
			while (!Characters.empty())
			{
				RemoveCharacter(Characters.begin()->first);
			}
			while (!Records.empty())
			{
				RemoveBody(Records.begin()->first);
			}
		}
		System.reset();
		BroadPhaseView.reset();
		Jobs.reset();
		Allocator.reset();
		Touching.clear();
		Sources = {};
		Unsettled.clear();
		Wakes.clear();
		BodyIds.Reset();
		ConstraintIds.Reset();
		CharacterIds.Reset();
		HeldTo.clear();
		Failed.clear();
		Reported.clear();
		Problems.clear();
		Commands.Clear();
		Synced = false;
		Stepped = false;
		Gravity = Setup.Settings.Gravity;
	}

	bool PhysicsWorld::Impl::SyncAll(Gambit::World& world, float deltaTime)
	{
		Synced = true;
		const bool rebuilt = Sources.Update(
			world, [this, &world](UUID entity, const std::string& problem) { Report(world, entity, problem); });
		const auto characters = world.View<CharacterControllerComponent>();
		if (System == nullptr && Sources.GetCount() == 0 && characters.begin() == characters.end())
		{
			return false;
		}
		EnsureSystem();
		SyncCharacters(world);
		SyncBodies(world, rebuilt, deltaTime);
		SyncJoints(world);
		return true;
	}

	// D-101: the same body, constraint and character identities, made in the same order, then Jolt's own state.
	void PhysicsWorld::Impl::CopyFrom(const Impl& source)
	{
		Gravity = source.Gravity;
		Synced = source.Synced;
		Stepped = source.Stepped;
		Touching = source.Touching;
		BodyIds = source.BodyIds;
		ConstraintIds = source.ConstraintIds;
		CharacterIds = source.CharacterIds;
		HeldTo = source.HeldTo;
		Unsettled = source.Unsettled;
		Failed = source.Failed;
		Reported = source.Reported;
		Problems = source.Problems;
		Commands = source.Commands;
		if (source.System == nullptr)
		{
			return;
		}
		EnsureSystem();
		System->SetGravity(ToJolt(Gravity));

		// By id: Jolt searches all free ones before it for one that is not the next.
		std::vector<std::pair<uint32_t, UUID>> bodies;
		for (const auto& [entity, record] : source.Records)
		{
			bodies.emplace_back(record.Id.GetIndex(), entity);
		}
		std::ranges::sort(bodies);
		Records = source.Records;
		for (const auto& [index, entity] : bodies)
		{
			BodyRecord& record = Records.at(entity);
			const JPH::BodyLockRead lock(source.System->GetBodyLockInterfaceNoLock(), record.Id);
			GB_CORE_VERIFY(lock.Succeeded(), "a recorded body is missing");
			const JPH::Body& body = lock.GetBody();
			const Pose pose{ ToGlm(body.GetPosition()), ToGlm(body.GetRotation()) };
			const bool moving = !body.IsStatic();
			MakeBody(
				entity, record, pose, moving ? ToGlm(body.GetLinearVelocity()) : glm::vec3(0.0f),
				moving ? ToGlm(body.GetAngularVelocity()) : glm::vec3(0.0f));
		}
		AddNewBodies();
		for (const auto& [entity, record] : source.Characters)
		{
			const auto [added, inserted] = Characters.emplace(entity, record);
			MakeCharacter(entity, added->second, ToGlm(record.Character->GetPosition()));
		}
		for (const JointRecord& record : source.Joints)
		{
			const JPH::BodyID first = FindBody(record.Frame.ConnectedBody);
			const JPH::BodyID second = FindBody(record.Frame.Body);
			const JPH::BodyLockInterface& locks = System->GetBodyLockInterfaceNoLock();
			JPH::Body* firstBody = first.IsInvalid() ? &JPH::Body::sFixedToWorld : locks.TryGetBody(first);
			JPH::Body* secondBody = locks.TryGetBody(second);
			GB_CORE_VERIFY(firstBody != nullptr && secondBody != nullptr, "a joint without its bodies");
			AddJoint(record, *firstBody, *secondBody);
		}

		// Jolt's state: velocities, sleep timers, active bodies, joint impulses and (after a step) the contact cache.
		auto state =
			JPH::EStateRecorderState::Global | JPH::EStateRecorderState::Bodies | JPH::EStateRecorderState::Constraints;
		if (Stepped)
		{
			state = JPH::EStateRecorderState::All;
		}
		JPH::StateRecorderImpl recorder;
		source.System->SaveState(recorder, state);
		recorder.Rewind();
		GB_CORE_VERIFY(System->RestoreState(recorder), "the physics state could not be copied");
		for (const auto& [entity, record] : source.Characters)
		{
			JPH::StateRecorderImpl character;
			record.Character->SaveState(character);
			character.Rewind();
			Characters.at(entity).Character->RestoreState(character);
		}
	}

	// ---- PhysicsWorld ----

	PhysicsWorld::PhysicsWorld(const PhysicsSetup& setup)
		: m_Impl(CreateScope<Impl>(setup))
	{}

	PhysicsWorld::~PhysicsWorld() = default;

	PhysicsWorld* PhysicsWorld::Find(const World& world) noexcept
	{
		return world.FindResource<PhysicsWorld>();
	}

	uint32_t PhysicsWorld::GetAssertCount() noexcept
	{
		return JoltRuntime::GetAssertCount();
	}

	Scope<IWorldResource> PhysicsWorld::Clone() const
	{
		auto copy = CreateScope<PhysicsWorld>(m_Impl->Setup);
		copy->m_Impl->CopyFrom(*m_Impl);
		return copy;
	}

	void PhysicsWorld::Reset()
	{
		m_Impl->Clear();
	}

	void PhysicsWorld::Sync(World& world)
	{
		m_Impl->SyncAll(world, 0.0f);
	}

	void PhysicsWorld::Step(World& world, float deltaTime)
	{
		Impl& impl = *m_Impl;
		if (!(deltaTime > 0.0f) || !std::isfinite(deltaTime))
		{
			return;
		}
		if (!impl.SyncAll(world, deltaTime))
		{
			impl.Commands.Clear();
			return;
		}
		impl.ApplyCommands(deltaTime);
		impl.UpdateCharacters(world, deltaTime);

		std::vector<UUID> moved;
		impl.CollectActive(moved);
		const auto steps = static_cast<int>(impl.Setup.Settings.CollisionSteps);
		const JPH::EPhysicsUpdateError errors = impl.UpdateSystem(deltaTime, steps);
		impl.Stepped = true;
		// What Jolt drops on these depends on thread timing (D-101).
		if ((errors & JPH::EPhysicsUpdateError::BodyPairCacheFull) != JPH::EPhysicsUpdateError::None)
		{
			impl.Report(world, UUID(), "too many body pairs: raise Physics.MaxBodyPairs in the project settings");
		}
		if ((errors & (JPH::EPhysicsUpdateError::ManifoldCacheFull | JPH::EPhysicsUpdateError::ContactConstraintsFull))
		    != JPH::EPhysicsUpdateError::None)
		{
			impl.Report(
				world, UUID(), "too many contacts: raise Physics.MaxContactConstraints in the project settings");
		}

		impl.CollectActive(moved);
		impl.WriteBackBodies(world, moved);
		impl.EmitContacts(world);
		impl.BreakJoints(world, deltaTime / static_cast<float>(steps));
	}

	bool PhysicsWorld::IsSynced() const noexcept
	{
		return m_Impl->Synced;
	}

	PhysicsCommands& PhysicsWorld::GetCommands() noexcept
	{
		return m_Impl->Commands;
	}

	const PhysicsSettings& PhysicsWorld::GetSettings() const noexcept
	{
		return m_Impl->Setup.Settings;
	}

	glm::vec3 PhysicsWorld::GetGravity() const noexcept
	{
		return m_Impl->Gravity;
	}

	bool PhysicsWorld::SetGravity(const glm::vec3& gravity)
	{
		if (!IsValidGravity(gravity))
		{
			return false;
		}
		if (gravity == m_Impl->Gravity)
		{
			return true;
		}
		m_Impl->Gravity = gravity;
		if (m_Impl->System != nullptr)
		{
			m_Impl->System->SetGravity(ToJolt(gravity));
			for (const auto& [entity, record] : m_Impl->Records)
			{
				if (record.Params.Type == BodyType::Dynamic)
				{
					m_Impl->Bodies_().ActivateBody(record.Id);
				}
			}
		}
		return true;
	}

	std::optional<uint32_t> PhysicsWorld::FindLayer(std::string_view name) const noexcept
	{
		return m_Impl->FindLayerIndex(name);
	}

	size_t PhysicsWorld::GetBodyCount() const noexcept
	{
		return m_Impl->Records.size();
	}

	size_t PhysicsWorld::GetJointCount() const noexcept
	{
		return m_Impl->Joints.size();
	}

	size_t PhysicsWorld::GetCharacterCount() const noexcept
	{
		return m_Impl->Characters.size();
	}

	bool PhysicsWorld::IsAwake(UUID entity) const
	{
		const JPH::BodyID id = m_Impl->FindBody(entity);
		return !id.IsInvalid() && m_Impl->System->GetBodyInterface().IsActive(id);
	}

	std::span<const std::string> PhysicsWorld::GetProblems() const noexcept
	{
		return m_Impl->Problems;
	}
}
