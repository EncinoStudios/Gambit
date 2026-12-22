#include "gbpch.h"

#include "Gambit/Platform/ScopedClassicLocale.h"

#include <clocale>
#if defined(GB_PLATFORM_MACOS)
#	include <xlocale.h>
#endif

namespace Gambit
{
#if defined(GB_PLATFORM_WINDOWS)
	ScopedClassicLocale::ScopedClassicLocale()
		: m_PreviousMode(_configthreadlocale(_ENABLE_PER_THREAD_LOCALE))
	{
		if (const char* current = std::setlocale(LC_ALL, nullptr);
		    current != nullptr && std::string_view(current) != "C")
		{
			m_Previous = current;
			std::setlocale(LC_ALL, "C");
		}
	}

	ScopedClassicLocale::~ScopedClassicLocale()
	{
		if (!m_Previous.empty())
		{
			std::setlocale(LC_ALL, m_Previous.c_str());
		}
		_configthreadlocale(m_PreviousMode);
	}
#else
	ScopedClassicLocale::ScopedClassicLocale()
	{
		static const locale_t s_Classic = newlocale(LC_ALL_MASK, "C", nullptr);
		GB_CORE_ASSERT(s_Classic != nullptr, "every C library has the \"C\" locale");
		m_Previous = uselocale(s_Classic);
	}

	ScopedClassicLocale::~ScopedClassicLocale()
	{
		uselocale(static_cast<locale_t>(m_Previous));
	}
#endif
}
