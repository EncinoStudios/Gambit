#include "gbpch.h"

#include "Gambit/Core/ClosestNames.h"

#include <algorithm>
#include <utility>

namespace Gambit
{
	namespace
	{
		// Longer texts are no misspelled names, and comparing them would take long.
		constexpr size_t MaxLength = 128;

		std::string ToLower(std::string_view text)
		{
			std::string lower(text);
			for (char& character : lower)
			{
				character = character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
			}
			return lower;
		}

		size_t EditDistance(std::string_view a, std::string_view b)
		{
			std::vector<size_t> previous(b.size() + 1);
			std::vector<size_t> current(b.size() + 1);
			for (size_t j = 0; j <= b.size(); ++j)
			{
				previous[j] = j;
			}
			for (size_t i = 1; i <= a.size(); ++i)
			{
				current[0] = i;
				for (size_t j = 1; j <= b.size(); ++j)
				{
					const size_t substitution = previous[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
					current[j] = std::min({ previous[j] + 1, current[j - 1] + 1, substitution });
				}
				std::swap(previous, current);
			}
			return previous[b.size()];
		}
	}

	std::vector<std::string>
	FindClosestNames(std::string_view text, const std::vector<std::string>& candidates, size_t limit)
	{
		if (text.empty() || text.size() > MaxLength)
		{
			return {};
		}
		const std::string wanted = ToLower(text);
		// Two changes make another word of a short one ("Step", "Skip").
		const size_t threshold = text.size() <= 4 ? 1 : std::max<size_t>(2, text.size() / 3);
		std::vector<std::pair<size_t, std::string>> scored;
		for (const std::string& candidate : candidates)
		{
			const std::string name = ToLower(candidate);
			const size_t distance = EditDistance(wanted, name);
			// A name that merely extends or abbreviates the text is also a good guess, but not a letter ("zero", "z").
			const bool related = name.starts_with(wanted) || (name.size() > 2 && wanted.starts_with(name));
			// Any other letter is one change away from a single one ("w", "x"): only the other case of it is close.
			if (text.size() == 1 ? distance == 0 : distance <= threshold || related)
			{
				scored.emplace_back(related ? std::min<size_t>(distance, 1) : distance, candidate);
			}
		}
		std::ranges::stable_sort(scored, {}, &std::pair<size_t, std::string>::first);
		std::vector<std::string> names;
		for (size_t index = 0; index < scored.size() && index < limit; ++index)
		{
			names.push_back(std::move(scored[index].second));
		}
		return names;
	}
}
