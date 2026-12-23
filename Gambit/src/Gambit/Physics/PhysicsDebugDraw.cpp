#include "gbpch.h"

#include "Gambit/Physics/PhysicsWorld.h"

#include <Jolt/Jolt.h>

#include "Gambit/Physics/Internal/JoltConversions.h"
#include "Gambit/Physics/Internal/PhysicsWorldImpl.h"
#include "Gambit/Renderer/DebugDraw.h"

#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/TransformedShape.h>

#include <array>

// Outlines of what Jolt collides: the triangle edges of every body's shape.

namespace Gambit
{
	namespace
	{
		const glm::vec4 StaticColor(0.5f, 0.5f, 0.5f, 1.0f);
		const glm::vec4 AwakeColor(0.1f, 0.9f, 0.2f, 1.0f);
		const glm::vec4 AsleepColor(0.2f, 0.4f, 0.9f, 1.0f);
		const glm::vec4 KinematicColor(0.9f, 0.8f, 0.1f, 1.0f);
		const glm::vec4 SensorColor(0.9f, 0.2f, 0.9f, 1.0f);

		void DrawShape(const JPH::Body& body, const glm::vec4& color, DebugDrawList& list, float duration)
		{
			const JPH::AABox everywhere = JPH::AABox::sBiggest();
			JPH::AllHitCollisionCollector<JPH::TransformedShapeCollector> leaves;
			body.GetTransformedShape().CollectTransformedShapes(everywhere, leaves);
			for (const JPH::TransformedShape& leaf : leaves.mHits)
			{
				JPH::Shape::GetTrianglesContext context;
				leaf.GetTrianglesStart(context, everywhere, JPH::RVec3::sZero());
				std::array<JPH::Float3, 3 * JPH::Shape::cGetTrianglesMinTrianglesRequested> vertices;
				for (;;)
				{
					const int count =
						leaf.GetTrianglesNext(context, JPH::Shape::cGetTrianglesMinTrianglesRequested, vertices.data());
					if (count == 0 || list.GetLineCount() >= DebugDrawList::MaxLines)
					{
						break;
					}
					for (size_t triangle = 0; triangle < static_cast<size_t>(count); ++triangle)
					{
						for (size_t corner = 0; corner < 3; ++corner)
						{
							const JPH::Float3& a = vertices[triangle * 3 + corner];
							const JPH::Float3& b = vertices[triangle * 3 + (corner + 1) % 3];
							list.DrawLine({ a.x, a.y, a.z }, { b.x, b.y, b.z }, color, duration);
						}
					}
				}
			}
		}
	}

	void PhysicsWorld::DrawColliders(DebugDrawList& list, float duration) const
	{
		if (m_Impl->System == nullptr)
		{
			return;
		}
		const JPH::BodyLockInterface& locks = m_Impl->System->GetBodyLockInterfaceNoLock();
		const auto draw = [&](const JPH::BodyID& id) {
			const JPH::BodyLockRead lock(locks, id);
			if (!lock.Succeeded())
			{
				return;
			}
			const JPH::Body& body = lock.GetBody();
			glm::vec4 color = StaticColor;
			if (body.IsSensor())
			{
				color = SensorColor;
			}
			else if (body.IsKinematic())
			{
				color = KinematicColor;
			}
			else if (body.IsDynamic())
			{
				color = body.IsActive() ? AwakeColor : AsleepColor;
			}
			DrawShape(body, color, list, duration);
		};
		for (const auto& [entity, record] : m_Impl->Records)
		{
			draw(record.Id);
		}
		for (const auto& [entity, record] : m_Impl->Characters)
		{
			draw(record.InnerBody);
		}
	}
}
