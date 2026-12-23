#pragma once

#include <cstdint>
#include <set>
#include <vector>

namespace Gambit
{
	// Hands out the lowest free index (D-101: never Jolt's free list or global counters). A plain value: copying a
	// physics world copies it. The sequence number tells a reused index from its earlier users.
	class IndexAllocator
	{
	public:
		[[nodiscard]] uint32_t Allocate()
		{
			if (!m_Free.empty())
			{
				const uint32_t index = *m_Free.begin();
				m_Free.erase(m_Free.begin());
				return index;
			}
			m_Sequence.push_back(0);
			return static_cast<uint32_t>(m_Sequence.size() - 1);
		}

		// What Allocate will return.
		[[nodiscard]] uint32_t GetNext() const
		{
			return m_Free.empty() ? static_cast<uint32_t>(m_Sequence.size()) : *m_Free.begin();
		}

		void Release(uint32_t index)
		{
			++m_Sequence[index];
			m_Free.insert(index);
		}

		[[nodiscard]] uint8_t GetSequence(uint32_t index) const { return m_Sequence[index]; }

		void Reset()
		{
			m_Free.clear();
			m_Sequence.clear();
		}

	private:
		std::set<uint32_t> m_Free;
		std::vector<uint8_t> m_Sequence;
	};
}
