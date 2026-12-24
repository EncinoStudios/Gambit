#include <doctest/doctest.h>

#include "Gambit/Core/DependencyOrder.h"
#include "Gambit/Math/Random.h"

#include <algorithm>
#include <set>

using namespace Gambit;

namespace
{
	using Needs = std::vector<std::vector<uint32_t>>;

	// The definition, step by step: next is always the smallest number that needs nothing left, or, in a circle that
	// needs nothing else, the smallest of the circle.
	std::vector<uint32_t> OrderByDefinition(const Needs& needs)
	{
		std::set<uint32_t> left;
		for (uint32_t number = 0; number < needs.size(); ++number)
		{
			left.insert(number);
		}
		const auto allNeeds = [&](uint32_t start) {
			std::set<uint32_t> found;
			std::vector<uint32_t> pending{ start };
			while (!pending.empty())
			{
				const uint32_t next = pending.back();
				pending.pop_back();
				for (const uint32_t need : needs[next])
				{
					if (left.contains(need) && found.insert(need).second)
					{
						pending.push_back(need);
					}
				}
			}
			return found;
		};
		std::vector<uint32_t> order;
		while (!left.empty())
		{
			const auto next = std::ranges::find_if(left, [&](uint32_t number) {
				return std::ranges::all_of(
					allNeeds(number), [&](uint32_t need) { return need == number || allNeeds(need).contains(number); });
			});
			REQUIRE(next != left.end());
			order.push_back(*next);
			left.erase(next);
		}
		return order;
	}
}

TEST_CASE("DependencyOrder: everything comes after what it needs, circles start at their smallest number")
{
	CHECK(OrderByNeeds(Needs{}).empty());
	CHECK(OrderByNeeds(Needs{ {}, {}, {} }) == std::vector<uint32_t>{ 0, 1, 2 });
	CHECK(OrderByNeeds(Needs{ { 1 }, { 2 }, {} }) == std::vector<uint32_t>{ 2, 1, 0 });
	CHECK(OrderByNeeds(Needs{ { 0 }, { 1, 1 } }) == std::vector<uint32_t>{ 0, 1 });
	// 1 -> 2 -> 3 -> 1 is a circle, which 0 needs and which needs 4.
	CHECK(OrderByNeeds(Needs{ { 2 }, { 2 }, { 3, 4 }, { 1 }, {} }) == std::vector<uint32_t>{ 4, 1, 3, 2, 0 });
	// Everyone needs everyone.
	CHECK(
		OrderByNeeds(Needs{ { 1, 2, 3 }, { 0, 2, 3 }, { 0, 1, 3 }, { 0, 1, 2 } })
		== std::vector<uint32_t>{ 0, 1, 2, 3 });
}

TEST_CASE("DependencyOrder: random needs are ordered as defined")
{
	Random random(41);
	for (int sample = 0; sample < 300; ++sample)
	{
		const auto count = static_cast<uint32_t>(random.RangeInt(1, 9));
		Needs needs(count);
		const int edges = random.RangeInt(0, static_cast<int>(2 * count));
		for (int edge = 0; edge < edges; ++edge)
		{
			const auto from = static_cast<size_t>(random.RangeInt(0, static_cast<int>(count) - 1));
			needs[from].push_back(static_cast<uint32_t>(random.RangeInt(0, static_cast<int>(count) - 1)));
		}
		const std::vector<uint32_t> order = OrderByNeeds(needs);
		const std::vector<uint32_t> expected = OrderByDefinition(needs);
		REQUIRE(std::ranges::is_permutation(order, expected));
		// What does not depend on each other may come in any order.
		const auto before = [](const std::vector<uint32_t>& list, uint32_t a, uint32_t b) {
			return std::ranges::find(list, a) < std::ranges::find(list, b);
		};
		for (uint32_t number = 0; number < count; ++number)
		{
			for (const uint32_t need : needs[number])
			{
				CHECK(before(order, need, number) == before(expected, need, number));
			}
		}
	}
}

TEST_CASE("DependencyOrder: long lines and circles take time in proportion")
{
	constexpr uint32_t Count = 20'000;
	for (const bool circle : { false, true })
	{
		Needs needs(Count);
		for (uint32_t number = 0; number + 1 < Count; ++number)
		{
			needs[number].push_back(number + 1);
		}
		if (circle)
		{
			needs.back().push_back(0);
		}
		const std::vector<uint32_t> order = OrderByNeeds(needs);
		REQUIRE(order.size() == Count);
		CHECK(order.front() == (circle ? 0 : Count - 1));
		CHECK(order.back() == (circle ? 1 : 0));
	}
}
