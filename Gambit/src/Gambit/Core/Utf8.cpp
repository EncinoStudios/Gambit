#include "gbpch.h"

#include "Gambit/Core/Utf8.h"

namespace Gambit
{
	namespace
	{
		// The number of bytes of the well-formed sequence that starts at `index`; 0 when there is none.
		size_t SequenceLength(std::string_view text, size_t index) noexcept
		{
			const auto lead = static_cast<unsigned char>(text[index]);
			size_t length = 1;
			uint32_t codepoint = lead;
			if (lead >= 0xC2 && lead <= 0xDF)
			{
				length = 2;
				codepoint = lead & 0x1Fu;
			}
			else if (lead >= 0xE0 && lead <= 0xEF)
			{
				length = 3;
				codepoint = lead & 0x0Fu;
			}
			else if (lead >= 0xF0 && lead <= 0xF4)
			{
				length = 4;
				codepoint = lead & 0x07u;
			}
			else if (lead >= 0x80)
			{
				return 0; // a continuation byte, or a lead byte of an overlong or out-of-range sequence
			}
			if (text.size() - index < length)
			{
				return 0;
			}
			for (size_t offset = 1; offset < length; ++offset)
			{
				const auto continuation = static_cast<unsigned char>(text[index + offset]);
				if ((continuation & 0xC0u) != 0x80u)
				{
					return 0;
				}
				codepoint = (codepoint << 6) | (continuation & 0x3Fu);
			}
			const bool overlong = (length == 3 && codepoint < 0x800) || (length == 4 && codepoint < 0x10000);
			const bool surrogate = codepoint >= 0xD800 && codepoint <= 0xDFFF;
			return overlong || codepoint > 0x10FFFF || surrogate ? 0 : length;
		}
	}

	bool IsValidUtf8(std::string_view text) noexcept
	{
		for (size_t index = 0; index < text.size();)
		{
			const size_t length = SequenceLength(text, index);
			if (length == 0)
			{
				return false;
			}
			index += length;
		}
		return true;
	}

	std::string EscapeInvalidUtf8(std::string_view text)
	{
		std::string escaped;
		escaped.reserve(text.size());
		for (size_t index = 0; index < text.size();)
		{
			const size_t length = SequenceLength(text, index);
			if (length == 0)
			{
				escaped += std::format("\\x{:02X}", static_cast<unsigned char>(text[index]));
				++index;
				continue;
			}
			escaped += text.substr(index, length);
			index += length;
		}
		return escaped;
	}
}
