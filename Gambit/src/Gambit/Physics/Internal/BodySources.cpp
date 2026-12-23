#include "gbpch.h"

#include <Jolt/Jolt.h>

#include "Gambit/ECS/World.h"
#include "Gambit/Physics/Internal/BodySources.h"

namespace Gambit
{
	namespace
	{
		[[nodiscard]] glm::quat NormalizedOrIdentity(const glm::quat& rotation)
		{
			const float length = glm::length(rotation);
			return std::isfinite(length) && length > 1.0e-3f ? rotation / length : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		}

		template<typename Component>
		[[nodiscard]] bool HoldsSameEntities(const entt::registry& registry, const std::vector<entt::entity>& entities)
		{
			const auto* storage = registry.storage<Component>();
			const size_t size = storage == nullptr ? 0 : storage->size();
			return size == entities.size()
				&& (size == 0 || std::equal(entities.begin(), entities.end(), storage->data()));
		}

		template<typename Component>
		void CopyEntities(const entt::registry& registry, std::vector<entt::entity>& entities)
		{
			entities.clear();
			if (const auto* storage = registry.storage<Component>(); storage != nullptr)
			{
				entities.assign(storage->data(), storage->data() + storage->size());
			}
		}

		void Read(const BoxColliderComponent& box, ColliderInput& input)
		{
			input.HalfExtents = box.HalfExtents;
			input.Position = box.Offset;
			input.Rotation = box.Rotation;
		}

		void Read(const SphereColliderComponent& sphere, ColliderInput& input)
		{
			input.Radius = sphere.Radius;
			input.Position = sphere.Offset;
		}

		void Read(const CapsuleColliderComponent& capsule, ColliderInput& input)
		{
			input.Radius = capsule.Radius;
			input.HalfHeight = capsule.HalfHeight;
			input.Position = capsule.Offset;
			input.Rotation = capsule.Rotation;
		}

		void Read(const CylinderColliderComponent& cylinder, ColliderInput& input)
		{
			input.Radius = cylinder.Radius;
			input.HalfHeight = cylinder.HalfHeight;
			input.Position = cylinder.Offset;
			input.Rotation = cylinder.Rotation;
		}

		void Read(const ConvexHullColliderComponent& hull, ColliderInput& input)
		{
			input.Mesh = hull.Mesh;
			if (!hull.Mesh.IsValid())
			{
				input.Points = hull.Points;
			}
			input.Position = hull.Offset;
			input.Rotation = hull.Rotation;
		}

		void Read(const MeshColliderComponent& mesh, ColliderInput& input)
		{
			input.Mesh = mesh.Mesh;
			input.Position = mesh.Offset;
			input.Rotation = mesh.Rotation;
		}

		// Calls `function` with the element of the tuple at `index`.
		template<typename Tuple, typename Function>
		void VisitAt(Tuple& tuple, size_t index, const Function& function)
		{
			size_t current = 0;
			std::apply([&](auto&... elements) { ((current++ == index ? function(elements) : void()), ...); }, tuple);
		}
	}

	SpaceToWorld SpaceToWorld::Child(const TransformComponent& transform) const
	{
		return { Matrix * transform.GetMatrix(), Rotation * NormalizedOrIdentity(transform.Rotation),
			     Scale * transform.Scale };
	}

	Pose SpaceToWorld::GetPose() const
	{
		return { glm::vec3(Matrix[3]), NormalizedOrIdentity(Rotation) };
	}

	SpaceToWorld ComputeSpace(const World& world, Entity entity)
	{
		auto& mutableWorld = const_cast<World&>(world); // GetParent only reads
		std::vector<const TransformComponent*> chain;
		for (Entity current = entity; current; current = mutableWorld.GetParent(current))
		{
			if (const auto* transform = current.TryGetComponent<TransformComponent>())
			{
				chain.push_back(transform);
			}
		}
		SpaceToWorld space;
		for (size_t index = chain.size(); index-- > 0;)
		{
			space = space.Child(*chain[index]);
		}
		return space;
	}

	bool BodySources::Update(World& world, const ReportFunction& report)
	{
		const entt::registry& registry = world.GetRegistry();
		if (!m_Built || !HasSameStructure(registry))
		{
			const BodySources before = std::exchange(*this, {});
			Rebuild(world, report);
			// What is the same as before is not changed: a level does not notice that something is spawned in it.
			size_t old = 0;
			for (Body& body : m_Bodies)
			{
				while (old < before.m_Bodies.size() && before.m_Bodies[old].EntityID < body.EntityID)
				{
					++old;
				}
				body.Changed = old == before.m_Bodies.size() || !IsSame(body, before, before.m_Bodies[old]);
			}
			return true;
		}
		UpdateNodes(registry);
		for (Body& body : m_Bodies)
		{
			body.Changed = m_Nodes[body.Node].Changed;
			for (uint32_t offset = 0; offset < body.ColliderCount; ++offset)
			{
				body.Changed = body.Changed || m_Nodes[m_Colliders[body.FirstCollider + offset].Node].Changed;
			}
		}
		std::apply([&](auto&... copies) { (UpdateValues(registry, copies), ...); }, m_Shapes);
		UpdateValues(registry, m_RigidBodies);
		return false;
	}

	bool BodySources::HasSameStructure(const entt::registry& registry) const
	{
		const auto same = [&registry]<typename Component>(const Copy<Component>& copy) {
			return HoldsSameEntities<Component>(registry, copy.Entities);
		};
		if (!std::apply([&same](const auto&... copies) { return (same(copies) && ...); }, m_Shapes)
		    || !same(m_RigidBodies) || !HoldsSameEntities<CharacterControllerComponent>(registry, m_Characters)
		    || !HoldsSameEntities<InactiveComponent>(registry, m_Inactive))
		{
			return false;
		}
		// The nodes are there: an entity that goes takes those below it along, which carry what was compared above.
		// Only one that has lost its children to another parent may be gone.
		const auto* relationships = registry.storage<RelationshipComponent>(); // null in a world without entities
		return std::ranges::all_of(m_Nodes, [&](const Node& node) {
			return registry.valid(node.Handle) && relationships->get(node.Handle).Parent == node.ParentID;
		});
	}

	void BodySources::UpdateNodes(const entt::registry& registry)
	{
		const auto* transforms = registry.storage<TransformComponent>();
		for (Node& node : m_Nodes)
		{
			const bool hasTransform = transforms != nullptr && transforms->contains(node.Handle);
			node.Changed = hasTransform != node.HasTransform || (node.Parent != None && m_Nodes[node.Parent].Changed);
			node.HasTransform = hasTransform;
			if (hasTransform)
			{
				const TransformComponent& local = transforms->get(node.Handle);
				node.Changed = node.Changed || !(local == node.Local);
				node.Local = local;
			}
			if (node.Changed)
			{
				node.Space = node.Parent != None ? m_Nodes[node.Parent].Space : SpaceToWorld();
				if (hasTransform)
				{
					node.Space = node.Space.Child(node.Local);
				}
			}
		}
	}

	template<typename Component>
	void BodySources::UpdateValues(const entt::registry& registry, Copy<Component>& copy)
	{
		if (copy.Entities.empty())
		{
			return;
		}
		const auto& storage = *registry.storage<Component>();
		for (size_t index = 0; index < copy.Entities.size(); ++index)
		{
			if (copy.Bodies[index] == None)
			{
				continue;
			}
			const Component& value = storage.get(copy.Entities[index]);
			if (!(value == copy.Values[index]))
			{
				copy.Values[index] = value;
				m_Bodies[copy.Bodies[index]].Changed = true;
			}
		}
	}

	void BodySources::Rebuild(World& world, const ReportFunction& report)
	{
		const entt::registry& registry = world.GetRegistry();
		m_Nodes.clear();
		m_Bodies.clear();
		m_Colliders.clear();
		CopyEntities<CharacterControllerComponent>(registry, m_Characters);
		CopyEntities<InactiveComponent>(registry, m_Inactive);

		std::vector<uint32_t> nodes; // by the index of the entity
		const auto nodeOf = [&nodes](entt::entity entity) -> uint32_t& {
			const size_t index = entt::to_entity(entity);
			if (index >= nodes.size())
			{
				nodes.resize(std::max(index + 1, nodes.size() * 2), None);
			}
			return nodes[index];
		};
		std::vector<Entity> chain;
		const auto addNode = [&](Entity entity) {
			chain.clear();
			uint32_t parent = None;
			for (Entity current = entity; current; current = world.GetParent(current))
			{
				if (const uint32_t known = nodeOf(current.GetHandle()); known != None)
				{
					parent = known;
					break;
				}
				chain.push_back(current);
			}
			for (size_t index = chain.size(); index-- > 0;)
			{
				Node node;
				node.Handle = chain[index].GetHandle();
				node.Parent = parent;
				node.ParentID = chain[index].GetComponent<RelationshipComponent>().Parent;
				if (parent != None)
				{
					m_Nodes[parent].HasChildren = true;
				}
				parent = static_cast<uint32_t>(m_Nodes.size());
				nodeOf(node.Handle) = parent;
				m_Nodes.push_back(std::move(node));
			}
			return parent;
		};

		// Every collider with the entity whose body it belongs to: the nearest, itself included, with a RigidBody. A
		// character has a shape of its own; without either above it the collider is a static body (D-105).
		struct Found
		{
			UUID BodyID;
			entt::entity Body;
			Collider Source;
		};
		std::vector<Found> found;
		const auto collect = [&]<typename Component>(Copy<Component>& copy, ColliderKind kind) {
			CopyEntities<Component>(registry, copy.Entities);
			copy.Bodies.assign(copy.Entities.size(), None);
			copy.Values.clear();
			copy.Values.reserve(copy.Entities.size());
			for (size_t index = 0; index < copy.Entities.size(); ++index)
			{
				const Entity entity(copy.Entities[index], &world);
				copy.Values.push_back(entity.GetComponent<Component>());
				if (!world.IsActive(entity))
				{
					continue;
				}
				const uint32_t node = addNode(entity); // also of one that makes no body until it has another parent
				Entity owner = entity;
				while (owner && !owner.HasComponent<RigidBodyComponent>()
				       && !owner.HasComponent<CharacterControllerComponent>())
				{
					owner = world.GetParent(owner);
				}
				if (owner && owner.HasComponent<CharacterControllerComponent>())
				{
					continue;
				}
				const Entity body = owner ? owner : entity;
				found.push_back({ body.GetUUID(),
				                  body.GetHandle(),
				                  { entity.GetUUID(), kind, static_cast<uint32_t>(index), node } });
			}
		};
		collect(std::get<0>(m_Shapes), ColliderKind::Box);
		collect(std::get<1>(m_Shapes), ColliderKind::Sphere);
		collect(std::get<2>(m_Shapes), ColliderKind::Capsule);
		collect(std::get<3>(m_Shapes), ColliderKind::Cylinder);
		collect(std::get<4>(m_Shapes), ColliderKind::ConvexHull);
		collect(std::get<5>(m_Shapes), ColliderKind::Mesh);

		// Bodies and their colliders do not depend on the order in which the storages hold them.
		std::ranges::sort(found, [](const Found& a, const Found& b) {
			return std::tie(a.BodyID, a.Source.EntityID, a.Source.Kind)
				< std::tie(b.BodyID, b.Source.EntityID, b.Source.Kind);
		});
		for (const Found& collider : found)
		{
			if (m_Bodies.empty() || m_Bodies.back().EntityID != collider.BodyID)
			{
				Body body;
				body.EntityID = collider.BodyID;
				body.Handle = collider.Body;
				body.Node = nodeOf(collider.Body);
				body.FirstCollider = static_cast<uint32_t>(m_Colliders.size());
				for (Entity above = world.GetParent(Entity(body.Handle, &world)); above && !body.Nested;
				     above = world.GetParent(above))
				{
					body.Nested =
						above.HasComponent<RigidBodyComponent>() || above.HasComponent<CharacterControllerComponent>();
				}
				m_Bodies.push_back(body);
			}
			++m_Bodies.back().ColliderCount;
			VisitAt(m_Shapes, static_cast<size_t>(collider.Source.Kind), [&](auto& copy) {
				copy.Bodies[collider.Source.Index] = static_cast<uint32_t>(m_Bodies.size() - 1);
			});
			m_Colliders.push_back(collider.Source);
		}

		CopyEntities<RigidBodyComponent>(registry, m_RigidBodies.Entities);
		m_RigidBodies.Bodies.assign(m_RigidBodies.Entities.size(), None);
		m_RigidBodies.Values.clear();
		m_RigidBodies.Values.reserve(m_RigidBodies.Entities.size());
		std::vector<UUID> withoutCollider;
		for (size_t index = 0; index < m_RigidBodies.Entities.size(); ++index)
		{
			const Entity entity(m_RigidBodies.Entities[index], &world);
			m_RigidBodies.Values.push_back(entity.GetComponent<RigidBodyComponent>());
			if (const size_t body = Find(entity.GetUUID()); body != GetCount())
			{
				m_RigidBodies.Bodies[index] = static_cast<uint32_t>(body);
				m_Bodies[body].RigidBody = static_cast<uint32_t>(index);
			}
			else if (world.IsActive(entity) && !entity.HasComponent<CharacterControllerComponent>())
			{
				withoutCollider.push_back(entity.GetUUID());
			}
		}
		std::ranges::sort(withoutCollider);
		for (const UUID entity : withoutCollider)
		{
			report(entity, "has a RigidBody but no collider");
		}

		m_Built = true;
		for (Node& node : m_Nodes)
		{
			const auto* transform = Entity(node.Handle, &world).TryGetComponent<TransformComponent>();
			node.HasTransform = transform != nullptr;
			node.Space = node.Parent != None ? m_Nodes[node.Parent].Space : SpaceToWorld();
			if (transform != nullptr)
			{
				node.Local = *transform;
				node.Space = node.Space.Child(node.Local);
			}
		}
	}

	bool BodySources::IsSame(const Body& body, const BodySources& other, const Body& otherBody) const
	{
		if (body.EntityID != otherBody.EntityID || body.Handle != otherBody.Handle
		    || body.ColliderCount != otherBody.ColliderCount
		    || (body.RigidBody == None) != (otherBody.RigidBody == None)
		    || (body.RigidBody != None
		        && !(m_RigidBodies.Values[body.RigidBody] == other.m_RigidBodies.Values[otherBody.RigidBody]))
		    || !(m_Nodes[body.Node].Space == other.m_Nodes[otherBody.Node].Space))
		{
			return false;
		}
		for (uint32_t offset = 0; offset < body.ColliderCount; ++offset)
		{
			const Collider& a = m_Colliders[body.FirstCollider + offset];
			const Collider& b = other.m_Colliders[otherBody.FirstCollider + offset];
			if (a.EntityID != b.EntityID || a.Kind != b.Kind)
			{
				return false;
			}
			bool same = false;
			VisitAt(m_Shapes, static_cast<size_t>(a.Kind), [&](const auto& copy) {
				const auto& otherCopy = std::get<std::remove_cvref_t<decltype(copy)>>(other.m_Shapes);
				same = copy.Values[a.Index] == otherCopy.Values[b.Index];
			});
			// The way up to the body, step by step.
			uint32_t node = a.Node;
			uint32_t otherNode = b.Node;
			while (same && node != body.Node && otherNode != otherBody.Node)
			{
				const Node& step = m_Nodes[node];
				const Node& otherStep = other.m_Nodes[otherNode];
				same = step.Handle == otherStep.Handle && step.HasTransform == otherStep.HasTransform
					&& step.Local == otherStep.Local;
				node = step.Parent;
				otherNode = otherStep.Parent;
			}
			if (!same || node != body.Node || otherNode != otherBody.Node)
			{
				return false;
			}
		}
		return true;
	}

	size_t BodySources::Find(UUID entity) const
	{
		const auto found = std::ranges::lower_bound(m_Bodies, entity, {}, &Body::EntityID);
		return found != m_Bodies.end() && found->EntityID == entity ? static_cast<size_t>(found - m_Bodies.begin())
																	: m_Bodies.size();
	}

	BodyDescription BodySources::Describe(size_t index) const
	{
		const Body& body = m_Bodies[index];
		BodyDescription description;
		description.HasRigidBody = body.RigidBody != None;
		if (description.HasRigidBody)
		{
			description.Settings = m_RigidBodies.Values[body.RigidBody];
		}
		else
		{
			description.Settings.Type = BodyType::Static;
		}
		description.World = m_Nodes[body.Node].Space.GetPose();
		const glm::vec3& bodyScale = m_Nodes[body.Node].Space.Scale;

		description.Colliders.reserve(body.ColliderCount);
		for (uint32_t offset = 0; offset < body.ColliderCount; ++offset)
		{
			const Collider& collider = m_Colliders[body.FirstCollider + offset];
			ColliderInput& input = description.Colliders.emplace_back();
			input.Kind = collider.Kind;
			input.Entity = collider.EntityID;
			VisitAt(m_Shapes, static_cast<size_t>(collider.Kind), [&](const auto& copy) {
				Read(copy.Values[collider.Index], input);
			});

			// Relative to the body's entity, in the body's space with its scale applied.
			glm::mat4 matrix(1.0f);
			glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
			glm::vec3 scale(1.0f);
			for (uint32_t current = collider.Node; current != body.Node; current = m_Nodes[current].Parent)
			{
				if (const Node& node = m_Nodes[current]; node.HasTransform)
				{
					matrix = node.Local.GetMatrix() * matrix;
					rotation = NormalizedOrIdentity(node.Local.Rotation) * rotation;
					scale *= node.Local.Scale;
				}
			}
			input.Scale = scale * bodyScale;
			const glm::vec3 local = input.Position;
			input.Position = glm::vec3(matrix[3]) * bodyScale + rotation * (local * input.Scale);
			input.Rotation = rotation * input.Rotation;
		}
		return description;
	}

	void BodySources::Accept(World& world, size_t index)
	{
		const Body& body = m_Bodies[index];
		Node& node = m_Nodes[body.Node];
		const Entity entity(body.Handle, &world);
		if (body.RigidBody != None)
		{
			const auto& written = entity.GetComponent<RigidBodyComponent>();
			RigidBodyComponent& known = m_RigidBodies.Values[body.RigidBody];
			known.LinearVelocity = written.LinearVelocity;
			known.AngularVelocity = written.AngularVelocity;
		}
		// What is below it moves along, which the next update has to find out.
		if (!node.HasChildren && node.HasTransform)
		{
			node.Local = entity.GetComponent<TransformComponent>();
			node.Space = (node.Parent != None ? m_Nodes[node.Parent].Space : SpaceToWorld()).Child(node.Local);
		}
	}
}
