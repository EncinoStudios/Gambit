#pragma once

#include <clocale>
#include <string>

namespace Gambit::Tests
{
	// Sets the locale of the process while it exists, to the first of the names that the machine knows (their spelling
	// differs between platforms).
	class ProcessLocale
	{
	public:
		template<typename... Names>
		explicit ProcessLocale(Names... names)
			: m_Previous(std::setlocale(LC_ALL, nullptr))
		{
			for (const char* name : { names... })
			{
				if (std::setlocale(LC_ALL, name) != nullptr)
				{
					m_IsSet = true;
					break;
				}
			}
		}
		~ProcessLocale() { std::setlocale(LC_ALL, m_Previous.c_str()); }
		ProcessLocale(const ProcessLocale&) = delete;
		ProcessLocale& operator=(const ProcessLocale&) = delete;

		[[nodiscard]] bool IsSet() const noexcept { return m_IsSet; }

	private:
		std::string m_Previous;
		bool m_IsSet = false;
	};
}
