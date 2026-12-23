#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace Gambit
{
	struct ApiEntry;

	struct ApiParameter
	{
		std::string Name; // "..." for variadic parameters
		std::string Type;
		bool Optional = false;
	};

	// The parts of a signature: "Name(a?: T, ...: U) -> R, S", "Name: T", "Name?: T" or "Name".
	struct ApiSignature
	{
		bool Callable = false;
		std::vector<ApiParameter> Parameters;
		std::vector<std::string> Returns;
		std::string Type;      // of a property or constant
		bool Optional = false; // a property that may be absent: "Name?: T"
	};

	[[nodiscard]] ApiSignature ParseApiSignature(const ApiEntry& entry);

	// Every way a documented function may be called: its signature and each "overload fun(...)" annotation.
	[[nodiscard]] std::vector<ApiSignature> GetApiForms(const ApiEntry& entry);

	// The most arguments a call of a documented function takes, its overloads included and without the object of a
	// method; nullopt for one that takes any number ("...").
	[[nodiscard]] std::optional<size_t> GetMaxArgumentCount(const ApiEntry& entry);
}
