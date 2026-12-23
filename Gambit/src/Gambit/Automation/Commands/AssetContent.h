#pragma once

#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Serialization/Json.h"

namespace Gambit::CommandSupport
{
	// What is in an asset, for asset.info: the meshes, skeletons and clips of a model, the size and bounds of a mesh,
	// the joints of a skeleton, the duration and events of a clip. Null for the types that have nothing of the kind.
	[[nodiscard]] Json DescribeAssetContent(AssetManager& assets, const Asset& asset);
}
