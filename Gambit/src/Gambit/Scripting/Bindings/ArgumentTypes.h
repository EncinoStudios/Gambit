#pragma once

#include "Gambit/Scripting/ApiRegistry.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct lua_State;

// What scripts are told about arguments of a wrong type and missing ones (D-133): the expectation is read from the
// signature that the ApiRegistry documents. Everything here is called once a call has failed, never before, so that
// a call that succeeds pays nothing and what a function accepts stays what it accepted.

namespace Gambit::Bindings
{
	// The members of a union type as a signature writes it ("string|integer"), a trailing '?' included.
	[[nodiscard]] std::vector<std::string_view> SplitArgumentType(std::string_view type);

	// Whether the type of a signature ("Vec3", "string|integer", "fun(t: TestContext)") is one that messages can be
	// made for. A test holds every signature of the API to this.
	[[nodiscard]] bool IsKnownArgumentType(std::string_view type);

	// The message for a failed call of a function, a method or a constructor, whose arguments are still the first
	// `given` values of the stack, `objects` of them the object (1 for a method or a constructor). `original` is the
	// error that the call raised. Nothing when the arguments are what the signature says, so that the error stands.
	[[nodiscard]] std::optional<std::string>
	DescribeArgumentError(lua_State* lua, const ApiEntry& entry, int given, int objects, std::string_view original);

	// The same for the failed metamethod of an operator ("add", "mul", ...) of a type whose operands the annotations of
	// its entry give.
	[[nodiscard]] std::optional<std::string>
	DescribeOperatorError(lua_State* lua, const ApiEntry& type, std::string_view operation);

	// The same for a failed assignment `object.key = value` of an object of a documented type, with the values of
	// `__newindex` on the stack.
	[[nodiscard]] std::optional<std::string>
	DescribeAssignmentError(lua_State* lua, const ApiRegistry& api, std::string_view type, std::string_view original);
}
