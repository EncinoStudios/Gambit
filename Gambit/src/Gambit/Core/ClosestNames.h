#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace Gambit
{
	// Up to `limit` of the candidates that look like a misspelling of `text`, closest first: a small edit distance
	// (the case of letters does not count), or a name that extends or abbreviates it.
	[[nodiscard]] std::vector<std::string>
	FindClosestNames(std::string_view text, const std::vector<std::string>& candidates, size_t limit = 3);
}
