#include "gbpch.h"

#include "Gambit/Renderer/Internal/GltfBudget.h"

namespace Gambit::Internal
{
	namespace
	{
		constexpr size_t FreeBytes = size_t{ 256 } << 20;
		// Quantized vertices grow the most: two bytes of an index become a vertex of its own (flat normals) of 80
		// bytes.
		constexpr size_t BytesPerFileByte = 64;
	}

	GltfBudget::GltfBudget(const cgltf_data& data)
	{
		size_t file = data.json_size;
		for (size_t index = 0; index < data.buffers_count; ++index)
		{
			file += data.buffers[index].size;
		}
		m_Left = FreeBytes + file * BytesPerFileByte;
	}

	Result<void> GltfBudget::Spend(size_t count, size_t size)
	{
		if (size != 0 && count > m_Left / size)
		{
			return Error("the file refers to the same data so often that it does not fit into memory");
		}
		m_Left -= count * size;
		return {};
	}
}
