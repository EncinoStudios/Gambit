#include <doctest/doctest.h>

#include "Gambit/Core/ClosestNames.h"

#include <string>
#include <vector>

using namespace Gambit;

TEST_CASE("Core: similar names are found, closest first")
{
	const std::vector<std::string> names{ "entity.create", "entity.destroy", "component.set", "undo" };
	CHECK(FindClosestNames("entity.creat", names, 3).front() == "entity.create");
	CHECK(FindClosestNames("componnet.set", names, 1) == std::vector<std::string>{ "component.set" });
	CHECK(FindClosestNames("entity", names) == std::vector<std::string>{ "entity.create", "entity.destroy" });
	CHECK(FindClosestNames("zzzzzzzz", names).empty());
	CHECK(FindClosestNames("", names).empty());
	CHECK(FindClosestNames("undo", {}).empty());
	CHECK(FindClosestNames(std::string(1'000'000, 'e'), names).empty());
}

TEST_CASE("Core: a similar name may differ in case, and a short one hardly at all")
{
	const std::vector<std::string> names{ "x", "Skip", "Tick", "IsValid", "Length" };
	CHECK(FindClosestNames("isvalid", names) == std::vector<std::string>{ "IsValid" });
	CHECK(FindClosestNames("LENGHT", names) == std::vector<std::string>{ "Length" });
	CHECK(FindClosestNames("tik", names) == std::vector<std::string>{ "Tick" });
	CHECK(FindClosestNames("Step", names).empty()); // two letters from Skip
	CHECK(FindClosestNames("xylophone", names).empty());
	CHECK(FindClosestNames("X", names) == std::vector<std::string>{ "x" });
	CHECK(FindClosestNames("w", names).empty());
	CHECK(FindClosestNames("T", names).empty()); // "Tick" is no misspelling of one letter
}
