#pragma once

#include "Gambit/Input/InputFrame.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <utility>

// How bindings read the arguments that name physical input (InputBindings.cpp reads it, TestBindings.cpp drives it).

namespace Gambit::Bindings
{
	// The value of a Key, MouseButton, ... constant: an integer from `first` to `count` - 1. `what` names the table of
	// constants and `function` the caller, for the error.
	template<typename E>
	[[nodiscard]] E
	CheckCode(const sol::object& value, std::string_view function, std::string_view what, int64_t first, E count)
	{
		const std::optional<int64_t> code = ToInteger(value);
		if (!code.has_value() || *code < first || *code >= static_cast<int64_t>(count))
		{
			ThrowScriptError("{0}: expected a {1} constant ({1}.<name>)", function, what);
		}
		return static_cast<E>(*code);
	}

	[[nodiscard]] inline KeyCode CheckKey(const sol::object& value, std::string_view function)
	{
		return CheckCode(value, function, "Key", 1, KeyCode::Count);
	}

	[[nodiscard]] inline MouseButton CheckMouseButton(const sol::object& value, std::string_view function)
	{
		return CheckCode(value, function, "MouseButton", 0, MouseButton::Count);
	}

	// The gamepads that an optional 1-based index names: that one, or all of them.
	[[nodiscard]] inline std::pair<size_t, size_t> CheckGamepads(const sol::object& value, std::string_view function)
	{
		if (!value.valid())
		{
			return { 0, MaxGamepads };
		}
		const std::optional<int64_t> index = ToInteger(value);
		if (!index.has_value() || *index < 1 || *index > static_cast<int64_t>(MaxGamepads))
		{
			ThrowScriptError("{}: a gamepad is a number from 1 to {}, or nil", function, MaxGamepads);
		}
		return { static_cast<size_t>(*index - 1), static_cast<size_t>(*index) };
	}
}
