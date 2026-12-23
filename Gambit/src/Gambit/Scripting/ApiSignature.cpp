#include "gbpch.h"

#include "Gambit/Scripting/ApiSignature.h"

#include "Gambit/Scripting/ApiRegistry.h"

#include <algorithm>

namespace Gambit
{
	namespace
	{
		std::string_view Trim(std::string_view text)
		{
			while (!text.empty() && text.front() == ' ')
			{
				text.remove_prefix(1);
			}
			while (!text.empty() && text.back() == ' ')
			{
				text.remove_suffix(1);
			}
			return text;
		}

		// Splits at the commas outside brackets: "a: fun(x, y), b?: { c: T, d: U }" has two parts.
		std::vector<std::string> SplitTopLevel(std::string_view text)
		{
			std::vector<std::string> parts;
			int depth = 0;
			size_t start = 0;
			for (size_t index = 0; index <= text.size(); ++index)
			{
				const char character = index < text.size() ? text[index] : ',';
				if (character == '(' || character == '{' || character == '[' || character == '<')
				{
					++depth;
				}
				else if (
					character == ')' || character == '}' || character == ']'
					|| (character == '>' && index > 0 && text[index - 1] != '-')) // not the arrow "->"
				{
					--depth;
				}
				else if (character == ',' && (depth == 0 || index == text.size()))
				{
					const std::string_view part = Trim(text.substr(start, index - start));
					if (!part.empty())
					{
						parts.emplace_back(part);
					}
					start = index + 1;
				}
			}
			return parts;
		}
	}

	ApiSignature ParseApiSignature(const ApiEntry& entry)
	{
		ApiSignature signature;
		const std::string_view text = entry.Signature;
		std::string_view rest = text;
		if (rest.starts_with(entry.Name))
		{
			rest.remove_prefix(entry.Name.size());
		}
		if (rest.starts_with("?:"))
		{
			signature.Optional = true;
			rest.remove_prefix(1);
		}
		if (rest.starts_with(':'))
		{
			signature.Type = Trim(rest.substr(1));
			return signature;
		}
		if (!rest.starts_with('('))
		{
			return signature;
		}
		signature.Callable = true;
		int depth = 0;
		size_t close = 0;
		for (size_t index = 0; index < rest.size(); ++index)
		{
			depth += rest[index] == '(' ? 1 : rest[index] == ')' ? -1 : 0;
			if (depth == 0)
			{
				close = index;
				break;
			}
		}
		for (const std::string& part : SplitTopLevel(rest.substr(1, close > 0 ? close - 1 : 0)))
		{
			ApiParameter parameter;
			const size_t colon = part.find(':');
			parameter.Name = Trim(std::string_view(part).substr(0, colon));
			parameter.Type =
				colon == std::string::npos ? "any" : std::string(Trim(std::string_view(part).substr(colon + 1)));
			if (parameter.Name.ends_with('?'))
			{
				parameter.Name.pop_back();
				parameter.Optional = true;
			}
			if (parameter.Type.ends_with('?'))
			{
				parameter.Type.pop_back();
				parameter.Optional = true;
			}
			signature.Parameters.push_back(std::move(parameter));
		}
		std::string_view returns = Trim(rest.substr(close + 1));
		if (returns.starts_with("->"))
		{
			signature.Returns = SplitTopLevel(Trim(returns.substr(2)));
		}
		return signature;
	}

	std::vector<ApiSignature> GetApiForms(const ApiEntry& entry)
	{
		std::vector<ApiSignature> forms{ ParseApiSignature(entry) };
		constexpr std::string_view Overload = "overload fun";
		for (const std::string& annotation : entry.Annotations)
		{
			if (annotation.starts_with(Overload))
			{
				ApiEntry other;
				other.Signature = annotation.substr(Overload.size());
				forms.push_back(ParseApiSignature(other));
			}
		}
		return forms;
	}

	std::optional<size_t> GetMaxArgumentCount(const ApiEntry& entry)
	{
		size_t count = 0;
		for (const ApiSignature& form : GetApiForms(entry))
		{
			if (std::ranges::any_of(
					form.Parameters, [](const ApiParameter& parameter) { return parameter.Name == "..."; }))
			{
				return std::nullopt;
			}
			count = std::max(count, form.Parameters.size());
		}
		return count;
	}
}
