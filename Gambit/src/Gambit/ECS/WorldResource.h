#pragma once

#include "Gambit/Core/Base.h"

#include <span>
#include <string>

namespace Gambit
{
	// Simulation state of one World that its components do not show (D-101: the physics engine's caches), owned by the
	// world and copied with it, so that a copy continues bit-identically. Not hashed: whatever matters must also reach
	// components or events.
	class IWorldResource
	{
	public:
		virtual ~IWorldResource() = default;

		// The same state for a copy of the world.
		[[nodiscard]] virtual Scope<IWorldResource> Clone() const = 0;
		// Back to the state before the first tick (World::BeginSimulation).
		virtual void Reset() = 0;
		// What of the world's content the simulation runs without, for the author to repair (D-113): `sim.run` lists it
		// and a test fails on it.
		[[nodiscard]] virtual std::span<const std::string> GetProblems() const noexcept { return {}; }
	};
}
