#pragma once

#include "Gambit/Core/Result.h"

#include <cgltf.h>

#include <cstddef>

namespace Gambit::Internal
{
	// How much memory the decoded content of one glTF file may take. Accessors, meshes and skins can be referred to any
	// number of times, so without a limit a small file could ask for any amount. Files that name their data once or a
	// few times stay far below it.
	class GltfBudget
	{
	public:
		explicit GltfBudget(const cgltf_data& data);

		// Takes `count` elements of `size` bytes from the budget, before they are allocated.
		[[nodiscard]] Result<void> Spend(size_t count, size_t size);

	private:
		size_t m_Left = 0;
	};
}
