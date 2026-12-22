#include <doctest/doctest.h>

#include "TestUtils/ProcessLocale.h"

#include "Gambit/Platform/ScopedClassicLocale.h"

#include <cstdio>
#include <string>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	std::string Print(double number)
	{
		char text[32];
		std::snprintf(text, sizeof(text), "%.1f", number);
		return text;
	}
}

TEST_CASE("Platform: ScopedClassicLocale hides the locale of the process and restores it")
{
	const std::string outside = Print(1.5);
	{
		const ScopedClassicLocale outer;
		const ScopedClassicLocale inner;
		CHECK(Print(1.5) == "1.5");
	}
	CHECK(Print(1.5) == outside);

	const ProcessLocale german("de_DE.UTF-8", "de-DE");
	if (!german.IsSet())
	{
		MESSAGE("skipped: this machine has no German locale");
		return;
	}
	CHECK(Print(1.5) == "1,5");
	{
		const ScopedClassicLocale outer;
		CHECK(Print(1.5) == "1.5");
		{
			const ScopedClassicLocale inner;
			CHECK(Print(1.5) == "1.5");
		}
		CHECK(Print(1.5) == "1.5");
	}
	CHECK(Print(1.5) == "1,5");
}
