#pragma once

#include <string>
#include <string_view>

struct lua_State;

// Reading or calling a member that an engine type or an engine table does not have is an error (D-137), where Lua would
// answer nil. The members are the names that the ApiRegistry documents. Only a miss gets here.

namespace Gambit
{
	class ApiRegistry;
}

namespace Gambit::Bindings
{
	// A key as messages show it: a long one is cut (a script can make it as long as its memory lasts).
	[[nodiscard]] std::string ShortenKey(std::string_view key);

	// "Vec3 has no member 'Normalized' (did you mean 'Normalize'?)", for the key at `key` of the stack. `owner` is the
	// name of a documented type or table.
	[[nodiscard]] std::string
	DescribeMissingMember(lua_State* lua, const ApiRegistry& api, std::string_view owner, int key);

	// Raises that error at the script line that reads the member. Does not return.
	int RaiseMissingMember(lua_State* lua, const ApiRegistry& api, std::string_view owner, int key);

	// Pushes the function that raises it, for the `__index` of a metatable: what the table itself holds is found before
	// Lua asks.
	void PushMissingMemberIndex(lua_State* lua, const ApiRegistry& api, std::string_view owner);

	// Gives the table at `table` a metatable, which scripts cannot get, that raises the error for what the table does
	// not hold. All tables guarded for one owner share it.
	void GuardMembers(lua_State* lua, int table, const ApiRegistry& api, std::string_view owner);

	// The same for a table whose members are what it holds and no documented ones (morph weights by their names): the
	// error suggests among those.
	void GuardOwnKeys(lua_State* lua, int table, std::string_view owner);

	// Whether the metatable at `index` is one that GuardMembers or GuardOwnKeys gave: the table is a plain one for the
	// rest.
	[[nodiscard]] bool IsMemberGuard(lua_State* lua, int index);
}
