#pragma once

namespace Gambit
{
	class ApiRegistry;

	// The Lua table Physics: queries, forces, velocities, gravity and collider outlines.
	void RegisterPhysicsScriptApi(ApiRegistry& registry);
}
