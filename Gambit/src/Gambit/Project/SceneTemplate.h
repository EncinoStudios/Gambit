#pragma once

#include <cstdint>

namespace Gambit
{
	class World;

	// What a new scene starts with.
	enum class SceneTemplate : uint8_t
	{
		Empty,    // nothing: for scenes that are only UI or data, or that scripts fill
		Starter3D // a camera, a sun and the built-in sky, so that what is added to the scene can be seen
	};

	// Adds the template's entities to a new world. Like all entities made by tools they get random UUIDs and leave the
	// world's own generator alone (D-054).
	void ApplySceneTemplate(World& world, SceneTemplate kind);
}
