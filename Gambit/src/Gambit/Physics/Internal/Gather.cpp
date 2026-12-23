#include "gbpch.h"

#include <Jolt/Jolt.h>

#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Physics/Internal/PhysicsWorldImpl.h"

// Reads the components that describe bodies: which entity owns which colliders, and where everything is.

namespace Gambit
{
	namespace
	{
		constexpr float MaxScale = 10000.0f;

		[[nodiscard]] glm::quat NormalizedOrIdentity(const glm::quat& rotation)
		{
			const float length = glm::length(rotation);
			return std::isfinite(length) && length > 1.0e-3f ? rotation / length : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		}

		// The nearest entity, the entity itself included, that owns colliders: one with a RigidBody or a
		// CharacterController.
		[[nodiscard]] Entity FindOwner(World& world, Entity entity)
		{
			for (Entity current = entity; current; current = world.GetParent(current))
			{
				if (current.HasComponent<RigidBodyComponent>() || current.HasComponent<CharacterControllerComponent>())
				{
					return current;
				}
			}
			return {};
		}

		// Where a collider entity is relative to the body's entity, in the body's space with its scale applied.
		void PlaceCollider(World& world, Entity body, Entity entity, const glm::vec3& bodyScale, ColliderInput& input)
		{
			glm::mat4 matrix(1.0f);
			glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
			glm::vec3 scale(1.0f);
			for (Entity current = entity; current && current != body; current = world.GetParent(current))
			{
				if (const auto* transform = current.TryGetComponent<TransformComponent>())
				{
					matrix = transform->GetMatrix() * matrix;
					rotation = NormalizedOrIdentity(transform->Rotation) * rotation;
					scale *= transform->Scale;
				}
			}
			input.Scale = scale * bodyScale;
			const glm::vec3 offset = input.Position;
			input.Position = glm::vec3(matrix[3]) * bodyScale + rotation * (offset * input.Scale);
			input.Rotation = rotation * input.Rotation;
		}

		template<typename Component, typename Fill>
		void GatherColliders(World& world, Gathered& gathered, ColliderKind kind, const Fill& fill)
		{
			for (const auto [handle, collider, id] : world.View<Component, IDComponent>().each())
			{
				const Entity entity(handle, &world);
				const Entity owner = FindOwner(world, entity);
				// Colliders without any body above them are static bodies of their own (D-105).
				const Entity body = owner ? owner : entity;
				if (body.HasComponent<CharacterControllerComponent>() || !world.IsActive(body))
				{
					continue;
				}
				ColliderInput input;
				input.Kind = kind;
				input.Entity = id.ID;
				fill(collider, input);
				GatheredBody& target = gathered.Bodies[body.GetUUID()];
				if (target.Colliders.empty())
				{
					target.Frame = ComputeFrame(world, body);
				}
				PlaceCollider(world, body, entity, target.Frame.Scale, input);
				target.Colliders.push_back(std::move(input));
			}
		}
	}

	EntityFrame ComputeFrame(const World& world, Entity entity)
	{
		EntityFrame frame;
		std::vector<const TransformComponent*> chain;
		uint32_t depth = 0;
		auto& mutableWorld = const_cast<World&>(world); // GetParent only reads
		for (Entity current = entity; current; current = mutableWorld.GetParent(current), ++depth)
		{
			chain.push_back(current.TryGetComponent<TransformComponent>());
		}
		frame.Depth = depth - 1;
		glm::mat4 matrix(1.0f);
		glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
		glm::vec3 scale(1.0f);
		// From the root down, the same products in the same order as the TransformSystem.
		for (size_t index = chain.size(); index-- > 0;)
		{
			if (index == 0)
			{
				frame.ParentMatrix = matrix;
				frame.ParentRotation = rotation;
			}
			if (const TransformComponent* transform = chain[index])
			{
				matrix = matrix * transform->GetMatrix();
				rotation = rotation * NormalizedOrIdentity(transform->Rotation);
				scale *= transform->Scale;
			}
		}
		frame.World.Position = glm::vec3(matrix[3]);
		frame.World.Rotation = NormalizedOrIdentity(rotation);
		frame.Scale = scale;
		return frame;
	}

	Gathered PhysicsWorld::Impl::Gather(World& world)
	{
		Gathered gathered;
		GatherColliders<BoxColliderComponent>(
			world, gathered, ColliderKind::Box, [](const BoxColliderComponent& box, ColliderInput& input) {
				input.HalfExtents = box.HalfExtents;
				input.Position = box.Offset;
				input.Rotation = box.Rotation;
			});
		GatherColliders<SphereColliderComponent>(
			world, gathered, ColliderKind::Sphere, [](const SphereColliderComponent& sphere, ColliderInput& input) {
				input.Radius = sphere.Radius;
				input.Position = sphere.Offset;
			});
		GatherColliders<CapsuleColliderComponent>(
			world, gathered, ColliderKind::Capsule, [](const CapsuleColliderComponent& capsule, ColliderInput& input) {
				input.Radius = capsule.Radius;
				input.HalfHeight = capsule.HalfHeight;
				input.Position = capsule.Offset;
				input.Rotation = capsule.Rotation;
			});
		GatherColliders<CylinderColliderComponent>(
			world, gathered, ColliderKind::Cylinder,
			[](const CylinderColliderComponent& cylinder, ColliderInput& input) {
				input.Radius = cylinder.Radius;
				input.HalfHeight = cylinder.HalfHeight;
				input.Position = cylinder.Offset;
				input.Rotation = cylinder.Rotation;
			});
		GatherColliders<ConvexHullColliderComponent>(
			world, gathered, ColliderKind::ConvexHull,
			[](const ConvexHullColliderComponent& hull, ColliderInput& input) {
				input.Mesh = hull.Mesh;
				if (!hull.Mesh.IsValid())
				{
					input.Points = hull.Points;
				}
				input.Position = hull.Offset;
				input.Rotation = hull.Rotation;
			});
		GatherColliders<MeshColliderComponent>(
			world, gathered, ColliderKind::Mesh, [](const MeshColliderComponent& mesh, ColliderInput& input) {
				input.Mesh = mesh.Mesh;
				input.Position = mesh.Offset;
				input.Rotation = mesh.Rotation;
			});

		for (const auto [handle, character, id] : world.View<CharacterControllerComponent, IDComponent>().each())
		{
			const Entity entity(handle, &world);
			gathered.Characters[id.ID].Frame = ComputeFrame(world, entity);
			if (entity.HasComponent<RigidBodyComponent>())
			{
				Report(&world, id.ID, "has a CharacterController and a RigidBody: the RigidBody is ignored");
			}
		}

		// The order of colliders does not depend on the order in which the storages hold them.
		for (auto& [uuid, body] : gathered.Bodies)
		{
			std::ranges::sort(body.Colliders, [](const ColliderInput& a, const ColliderInput& b) {
				return a.Entity != b.Entity ? a.Entity < b.Entity : a.Kind < b.Kind;
			});
			const Entity entity = world.TryGetEntity(uuid);
			if (const auto* settings = entity.TryGetComponent<RigidBodyComponent>())
			{
				body.HasRigidBody = true;
				body.Settings = *settings;
			}
			else
			{
				body.Settings.Type = BodyType::Static;
			}
			if (!IsUsablePosition(body.Frame.World.Position) || !IsFinite(body.Frame.Scale)
			    || std::max(
					   { std::abs(body.Frame.Scale.x), std::abs(body.Frame.Scale.y), std::abs(body.Frame.Scale.z) })
			        > MaxScale)
			{
				Report(&world, uuid, "its Transform is not finite or too large");
				body.Colliders.clear();
			}
		}
		for (const auto [handle, settings, id] : world.View<RigidBodyComponent, IDComponent>().each())
		{
			const Entity entity(handle, &world);
			if (!gathered.Bodies.contains(id.ID) && !entity.HasComponent<CharacterControllerComponent>())
			{
				Report(&world, id.ID, "has a RigidBody but no collider");
			}
		}
		return gathered;
	}
}
