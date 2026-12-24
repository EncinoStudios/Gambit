#include "gbpch.h"

#include "Gambit/Core/DependencyOrder.h"

#include <algorithm>
#include <limits>
#include <numeric>

namespace Gambit
{
	namespace
	{
		// Splits what needs each other in circles off, and those open at their first member.
		class Sorter
		{
		public:
			explicit Sorter(std::span<const std::vector<uint32_t>> needs)
				: m_Needs(needs), m_Group(needs.size()), m_Number(needs.size()), m_Low(needs.size())
			{}

			[[nodiscard]] std::vector<uint32_t> Run()
			{
				std::vector<uint32_t> all(m_Needs.size());
				std::iota(all.begin(), all.end(), 0u);
				Sort(all);
				return std::move(m_Order);
			}

		private:
			static constexpr uint32_t Closed = std::numeric_limits<uint32_t>::max();

			// Appends the members, in ascending order given, to the result.
			void Sort(std::span<const uint32_t> members)
			{
				std::vector<uint32_t> found;
				std::vector<size_t> ends;
				FindCircles(members, found, ends);
				size_t begin = 0;
				for (const size_t end : ends)
				{
					std::vector<uint32_t> circle(
						found.begin() + static_cast<std::ptrdiff_t>(begin),
						found.begin() + static_cast<std::ptrdiff_t>(end));
					std::ranges::sort(circle);
					m_Order.push_back(circle.front());
					if (circle.size() > 1)
					{
						// Without its first member there is one circle less.
						Sort(std::span(circle).subspan(1));
					}
					begin = end;
				}
			}

			// The strongly connected components of the members (Tarjan's algorithm, without recursion): one after the
			// other in `found`, each after those it needs, and where each ends there.
			void FindCircles(std::span<const uint32_t> members, std::vector<uint32_t>& found, std::vector<size_t>& ends)
			{
				struct Visit
				{
					uint32_t Member = 0;
					size_t Next = 0; // of its needs
				};
				const uint32_t group = ++m_Groups;
				for (const uint32_t member : members)
				{
					m_Group[member] = group;
					m_Number[member] = 0;
				}
				std::vector<Visit> path;
				std::vector<uint32_t> open;
				uint32_t count = 0;
				const auto enter = [&](uint32_t member) {
					m_Number[member] = m_Low[member] = ++count;
					open.push_back(member);
					path.push_back({ member });
				};
				for (const uint32_t start : members)
				{
					if (m_Number[start] == 0)
					{
						enter(start);
					}
					while (!path.empty())
					{
						const uint32_t member = path.back().Member;
						if (path.back().Next < m_Needs[member].size())
						{
							const uint32_t need = m_Needs[member][path.back().Next++];
							if (m_Group[need] != group)
							{
								continue;
							}
							if (m_Number[need] == 0)
							{
								enter(need);
							}
							else if (m_Low[need] != Closed)
							{
								m_Low[member] = std::min(m_Low[member], m_Number[need]);
							}
							continue;
						}
						path.pop_back();
						if (!path.empty())
						{
							uint32_t& above = m_Low[path.back().Member];
							above = std::min(above, m_Low[member]);
						}
						if (m_Low[member] == m_Number[member])
						{
							uint32_t closed = 0;
							do
							{
								closed = open.back();
								open.pop_back();
								m_Low[closed] = Closed;
								found.push_back(closed);
							} while (closed != member);
							ends.push_back(found.size());
						}
					}
				}
			}

			std::span<const std::vector<uint32_t>> m_Needs;
			std::vector<uint32_t> m_Group;  // the last group each was looked at in; others are ignored
			std::vector<uint32_t> m_Number; // in the order of the visits, from 1
			std::vector<uint32_t> m_Low;    // the smallest number of the circle each is known to be in
			std::vector<uint32_t> m_Order;
			uint32_t m_Groups = 0;
		};
	}

	std::vector<uint32_t> OrderByNeeds(std::span<const std::vector<uint32_t>> needs)
	{
		return Sorter(needs).Run();
	}
}
