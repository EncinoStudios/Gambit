#pragma once

#include "Gambit/Core/UUID.h"
#include "Gambit/ECS/Components/CoreComponents.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Physics/Components/PhysicsComponents.h"
#include "Gambit/Physics/Internal/ShapeBuilder.h"

#include <entt/entity/registry.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace Gambit
{
	class World;

	// A world transform as physics sees it: no shear, scale apart.
	struct Pose
	{
		glm::vec3 Position{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };

		[[nodiscard]] bool operator==(const Pose&) const = default;
	};

	// From an entity's space to the world: the same products in the same order as the TransformSystem's.
	struct SpaceToWorld
	{
		glm::mat4 Matrix{ 1.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		glm::vec3 Scale{ 1.0f }; // the product of the scales of the entity and its ancestors

		// The space of a child of this one.
		[[nodiscard]] SpaceToWorld Child(const TransformComponent& transform) const;
		[[nodiscard]] Pose GetPose() const;
		[[nodiscard]] bool operator==(const SpaceToWorld&) const = default;
	};

	// The space of an entity as its components are now; the world's own for no entity.
	[[nodiscard]] SpaceToWorld ComputeSpace(const World& world, Entity entity);

	// What the components say about one body.
	struct BodyDescription
	{
		bool HasRigidBody = false;
		RigidBodyComponent Settings; // the defaults, but static, for colliders without a RigidBody
		Pose World;
		std::vector<ColliderInput> Colliders;
	};

	// Which entities make bodies, from which colliders, and where they are (D-105). It remembers what it read, so that
	// a level that stands still costs a comparison per component and tick; what changed is described anew. A cache:
	// losing it changes nothing but the time the next update takes, which is what happens in a copied world.
	class BodySources
	{
	public:
		using ReportFunction = std::function<void(UUID entity, const std::string& problem)>;

		// Compares the world with what was read last. True when bodies may have come or gone.
		bool Update(World& world, const ReportFunction& report);

		// Bodies are numbered in the order of their UUIDs, until Update returns true.
		[[nodiscard]] size_t GetCount() const noexcept { return m_Bodies.size(); }
		[[nodiscard]] UUID GetEntity(size_t body) const { return m_Bodies[body].EntityID; }
		[[nodiscard]] entt::entity GetHandle(size_t body) const { return m_Bodies[body].Handle; }
		// Whether anything about the body may differ from the last update but one.
		[[nodiscard]] bool HasChanged(size_t body) const { return m_Bodies[body].Changed; }
		// Whether the entity is below another body or a character, whose motion it must not follow.
		[[nodiscard]] bool IsNested(size_t body) const { return m_Bodies[body].Nested; }
		// Greater than the ranks of the bodies above it.
		[[nodiscard]] uint32_t GetRank(size_t body) const { return m_Bodies[body].Node; }
		// The body of an entity; GetCount() without one.
		[[nodiscard]] size_t Find(UUID entity) const;

		[[nodiscard]] BodyDescription Describe(size_t body) const;

		// Physics has written the entity's Transform and velocities: they are no change for the next update.
		void Accept(World& world, size_t body);

	private:
		static constexpr uint32_t None = ~0u;

		// An entity that carries a collider or a body, or one above such an entity. Parents come first.
		struct Node
		{
			entt::entity Handle = entt::null;
			uint32_t Parent = None;
			UUID ParentID;
			bool HasTransform = false;
			bool HasChildren = false; // among the nodes
			bool Changed = true;
			TransformComponent Local;
			SpaceToWorld Space;
		};

		// The components of one type, in the order of their storage.
		template<typename Component>
		struct Copy
		{
			std::vector<entt::entity> Entities;
			std::vector<Component> Values;
			std::vector<uint32_t> Bodies; // which body each belongs to
		};

		struct Collider
		{
			UUID EntityID;
			ColliderKind Kind = ColliderKind::Box;
			uint32_t Index = 0; // in the Copy of its type
			uint32_t Node = 0;
		};

		struct Body
		{
			UUID EntityID;
			entt::entity Handle = entt::null;
			uint32_t Node = 0;
			uint32_t RigidBody = None; // in m_RigidBodies
			uint32_t FirstCollider = 0;
			uint32_t ColliderCount = 0;
			bool Nested = false;
			bool Changed = true;
		};

		// Whether the same entities have the same kinds of components and the same parents as before.
		[[nodiscard]] bool HasSameStructure(const entt::registry& registry) const;
		void Rebuild(World& world, const ReportFunction& report);
		// Whether a body of the same entity is described the same in both.
		[[nodiscard]] bool IsSame(const Body& body, const BodySources& other, const Body& otherBody) const;
		void UpdateNodes(const entt::registry& registry);
		template<typename Component>
		void UpdateValues(const entt::registry& registry, Copy<Component>& copy);

		std::vector<Node> m_Nodes;
		std::vector<Body> m_Bodies;
		std::vector<Collider> m_Colliders; // by body
		// In the order of ColliderKind.
		std::tuple<
			Copy<BoxColliderComponent>, Copy<SphereColliderComponent>, Copy<CapsuleColliderComponent>,
			Copy<CylinderColliderComponent>, Copy<ConvexHullColliderComponent>, Copy<MeshColliderComponent>>
			m_Shapes;
		Copy<RigidBodyComponent> m_RigidBodies;
		std::vector<entt::entity> m_Characters;
		std::vector<entt::entity> m_Inactive;
		bool m_Built = false;
	};
}
