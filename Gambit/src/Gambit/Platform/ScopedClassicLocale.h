#pragma once

#include "Gambit/Core/PlatformDetection.h"

#include <string>

namespace Gambit
{
	// Gives the calling thread the "C" locale while it exists, whatever locale the process has. C library functions
	// read the locale (the decimal point of printf and strtod, the letters of isalpha), and an application or a system
	// dialog may set the user's: code whose results must be the same everywhere (D-011) runs inside one of these when
	// it cannot avoid those functions.
	class ScopedClassicLocale
	{
	public:
		ScopedClassicLocale();
		~ScopedClassicLocale();
		ScopedClassicLocale(const ScopedClassicLocale&) = delete;
		ScopedClassicLocale& operator=(const ScopedClassicLocale&) = delete;

	private:
#if defined(GB_PLATFORM_WINDOWS)
		int m_PreviousMode = 0;
		std::string m_Previous; // empty when the thread had the "C" locale already
#else
		void* m_Previous = nullptr; // a locale_t
#endif
	};
}
