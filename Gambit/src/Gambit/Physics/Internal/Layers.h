#pragma once

// Jolt.h comes before every other Jolt header.
#include <Jolt/Jolt.h>

#include "Gambit/Physics/PhysicsSettings.h"

#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>

#include <array>
#include <cstdint>

// An object layer is the project's layer (the upper bits) and whether the body can move (the lowest bit), which picks
// one of two broad phase trees.

namespace Gambit
{
	[[nodiscard]] constexpr JPH::ObjectLayer MakeObjectLayer(uint32_t layer, bool moving) noexcept
	{
		return static_cast<JPH::ObjectLayer>(layer * 2 + (moving ? 1 : 0));
	}

	// Which project layers collide with which, from the project's rules.
	class CollisionMatrix
	{
	public:
		explicit CollisionMatrix(const PhysicsSettings& settings)
		{
			m_Masks.fill(~0u);
			const auto index = [&settings](const std::string& name) {
				return static_cast<uint32_t>(std::ranges::find(settings.Layers, name) - settings.Layers.begin());
			};
			std::array<uint32_t, PhysicsSettings::MaxLayers> allowed{};
			allowed.fill(~0u);
			for (const PhysicsCollisionRule& rule : settings.Collisions)
			{
				uint32_t mask = 0;
				for (const std::string& other : rule.CollidesWith)
				{
					mask |= 1u << index(other);
				}
				allowed[index(rule.Layer)] = mask;
			}
			for (uint32_t a = 0; a < PhysicsSettings::MaxLayers; ++a)
			{
				for (uint32_t b = 0; b < PhysicsSettings::MaxLayers; ++b)
				{
					if (((allowed[a] >> b) & 1u) == 0 || ((allowed[b] >> a) & 1u) == 0)
					{
						m_Masks[a] &= ~(1u << b);
					}
				}
			}
		}

		[[nodiscard]] bool Collide(uint32_t a, uint32_t b) const noexcept { return ((m_Masks[a] >> b) & 1u) != 0; }

	private:
		std::array<uint32_t, PhysicsSettings::MaxLayers> m_Masks{};
	};

	class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface
	{
	public:
		[[nodiscard]] JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
		[[nodiscard]] JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
		{
			return JPH::BroadPhaseLayer(static_cast<JPH::BroadPhaseLayer::Type>(layer & 1));
		}
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
		[[nodiscard]] const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override
		{
			return layer == JPH::BroadPhaseLayer(0) ? "Static" : "Moving";
		}
#endif
	};

	class ObjectVsBroadPhaseFilter final : public JPH::ObjectVsBroadPhaseLayerFilter
	{
	public:
		[[nodiscard]] bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broadPhase) const override
		{
			return (layer & 1) != 0 || broadPhase == JPH::BroadPhaseLayer(1);
		}
	};

	class LayerPairFilter final : public JPH::ObjectLayerPairFilter
	{
	public:
		explicit LayerPairFilter(const CollisionMatrix& matrix)
			: m_Matrix(matrix)
		{}

		[[nodiscard]] bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override
		{
			return ((a | b) & 1) != 0 && m_Matrix.Collide(a / 2u, b / 2u);
		}

	private:
		const CollisionMatrix& m_Matrix;
	};
}
