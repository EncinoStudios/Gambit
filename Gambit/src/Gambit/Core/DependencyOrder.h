#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace Gambit
{
	// The order in which to work on things of which number i needs those with the numbers needs[i] (each below
	// needs.size()) to be done before it. Where some need each other in a circle, the one with the smallest number goes
	// first, and so on with what is left of the circle; everything else comes after all that it needs.
	[[nodiscard]] std::vector<uint32_t> OrderByNeeds(std::span<const std::vector<uint32_t>> needs);
}
