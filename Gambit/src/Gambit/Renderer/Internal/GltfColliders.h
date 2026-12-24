#pragma once

#include "Gambit/Asset/AssetType.h"
#include "Gambit/Renderer/MeshSource.h"
#include "Gambit/Renderer/Model.h"
#include "Gambit/Serialization/Json.h"

#include <optional>
#include <string_view>

// Colliders by the name of a node (D-142).

namespace Gambit::Internal
{
	enum class ColliderSuffix : uint8_t
	{
		Mesh,    // _COL
		Convex,  // _CONVEXCOL
		Box,     // _BOXCOL
		Sphere,  // _SPHERECOL
		Capsule, // _CAPSULECOL
	};

	// The collider a node name asks for. A number that a tool appended to make the name unique (".001" in Blender, "1"
	// in Maya and Houdini) does not count.
	[[nodiscard]] std::optional<ColliderSuffix> FindColliderSuffix(std::string_view name);

	// Turns a node that draws `mesh` (the data of node.Mesh) into one that collides with it and draws nothing. The
	// box, sphere or capsule is fitted around the vertices in the space of the node, at the node's scale.
	void MakeCollider(ModelNode& node, ColliderSuffix suffix, const MeshData& mesh, LoadReport& report);
}
