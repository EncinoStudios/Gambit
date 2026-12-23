#include "gbpch.h"

#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/ApiSignature.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <algorithm>
#include <utility>

// The functions here run in place of C functions that sol2 made, whose data are their upvalues. They call the original
// directly, as the same Lua function with the same upvalues in front of their own: the call stack stays as it was, so
// that errors name the script line as before.

namespace Gambit
{
	namespace
	{
		// The upvalue of a checked function.
		struct ArgumentLimit
		{
			lua_CFunction Function = nullptr;
			int Count = 0;               // the most arguments, with the object of a method
			int Object = 0;              // 1 for a method, whose object no message counts
			std::array<char, 64> Name{}; // zero-terminated: nothing to destroy
		};

		template<int UpvalueCount>
		int CallChecked(lua_State* lua)
		{
			const auto& limit =
				*static_cast<const ArgumentLimit*>(lua_touserdata(lua, lua_upvalueindex(UpvalueCount + 1)));
			int given = lua_gettop(lua);
			while (given > limit.Count && lua_isnil(lua, given))
			{
				--given; // nil is how Lua says "not given"
			}
			if (given > limit.Count)
			{
				const int most = limit.Count - limit.Object;
				return luaL_error(
					lua, "%s: takes at most %d argument%s, got %d", limit.Name.data(), most, most == 1 ? "" : "s",
					given - limit.Object);
			}
			return limit.Function(lua);
		}

		// `__index` of a type with properties. sol2's own function would make a new closure of the unchecked method; it
		// still answers for everything that is not in the table of checked ones.
		template<int UpvalueCount>
		int IndexChecked(lua_State* lua)
		{
			if (lua_type(lua, 2) == LUA_TSTRING)
			{
				lua_pushvalue(lua, 2);
				if (lua_rawget(lua, lua_upvalueindex(UpvalueCount + 1)) != LUA_TNIL)
				{
					return 1;
				}
				lua_pop(lua, 1);
			}
			return (*static_cast<const lua_CFunction*>(lua_touserdata(lua, lua_upvalueindex(UpvalueCount + 2))))(lua);
		}

		constexpr int MaxUpvalues = 6; // sol2 uses up to five

		// By the number of upvalues of the original.
		using Wrappers = std::array<lua_CFunction, MaxUpvalues + 1>;
		constexpr auto Counts = std::make_integer_sequence<int, MaxUpvalues + 1>();
		template<int... Count>
		constexpr Wrappers MakeCallers(std::integer_sequence<int, Count...>)
		{
			return { &CallChecked<Count>... };
		}
		template<int... Count>
		constexpr Wrappers MakeIndexers(std::integer_sequence<int, Count...>)
		{
			return { &IndexChecked<Count>... };
		}
		constexpr Wrappers Callers = MakeCallers(Counts);
		constexpr Wrappers Indexers = MakeIndexers(Counts);

		// Pushes the upvalues of the C function at `function` and returns their number.
		size_t PushUpvalues(lua_State* lua, int function)
		{
			int count = 0;
			while (lua_getupvalue(lua, function, count + 1) != nullptr)
			{
				++count;
			}
			GB_CORE_VERIFY(count <= MaxUpvalues, "a script function made by sol2 has {} upvalues", count);
			return static_cast<size_t>(count);
		}

		// Replaces the C function on top of the stack by a checked one.
		void LimitFunction(lua_State* lua, const ApiEntry& entry, size_t count)
		{
			const int function = lua_gettop(lua);
			const size_t upvalues = PushUpvalues(lua, function);
			auto* limit = new (lua_newuserdatauv(lua, sizeof(ArgumentLimit), 0)) ArgumentLimit();
			limit->Function = lua_tocfunction(lua, function);
			limit->Object = entry.Kind == ApiEntryKind::Method ? 1 : 0;
			limit->Count = static_cast<int>(count) + limit->Object;
			std::copy_n(entry.Name.begin(), std::min(entry.Name.size(), limit->Name.size() - 1), limit->Name.begin());
			lua_pushcclosure(lua, Callers[upvalues], static_cast<int>(upvalues) + 1);
			lua_replace(lua, function);
		}

		// Puts the checked functions of the table at `functions` into the metatable on top of the stack.
		void ReplaceMembers(lua_State* lua, int functions)
		{
			const int metatable = lua_gettop(lua);
			lua_pushnil(lua);
			while (lua_next(lua, functions) != 0)
			{
				lua_pushvalue(lua, -2);
				lua_insert(lua, -2);
				lua_rawset(lua, metatable);
			}
		}

		// Makes the `__index` of the metatable on top of the stack find the checked functions first.
		void ReplaceIndex(lua_State* lua, int functions)
		{
			const int metatable = lua_gettop(lua);
			lua_pushliteral(lua, "__index");
			lua_pushvalue(lua, -1);
			if (lua_rawget(lua, metatable) == LUA_TFUNCTION && lua_iscfunction(lua, -1) != 0)
			{
				const int index = lua_gettop(lua);
				const size_t upvalues = PushUpvalues(lua, index);
				lua_pushvalue(lua, functions);
				*static_cast<lua_CFunction*>(lua_newuserdatauv(lua, sizeof(lua_CFunction), 0)) =
					lua_tocfunction(lua, index);
				lua_pushcclosure(lua, Indexers[upvalues], static_cast<int>(upvalues) + 2);
				lua_replace(lua, index);
				lua_rawset(lua, metatable);
			}
			lua_settop(lua, metatable);
		}
	}

	void ScriptBindingContext::Finish(const ApiRegistry& api)
	{
		lua_State* lua = m_Lua.lua_state();
		const int top = lua_gettop(lua);
		// The checked functions of each type.
		const int types = top + 1;
		lua_newtable(lua);
		for (const ApiEntry* entry : api.GetEntries())
		{
			const std::optional<size_t> count = GetMaxArgumentCount(*entry);
			if ((entry->Kind != ApiEntryKind::Function && entry->Kind != ApiEntryKind::Method) || !count)
			{
				continue;
			}
			const size_t separator = entry->Name.find_first_of(".:");
			const std::string owner = separator == std::string::npos ? std::string() : entry->Name.substr(0, separator);
			const std::string member = entry->Name.substr(separator == std::string::npos ? 0 : separator + 1);
			const auto type = std::ranges::find(m_Types, owner, &BoundType::Name);
			if (type != m_Types.end())
			{
				lua_getfield(lua, LUA_REGISTRYINDEX, type->Metatables[0].c_str());
			}
			else if (owner.empty())
			{
				lua_pushglobaltable(lua);
			}
			else
			{
				lua_getglobal(lua, owner.c_str());
			}
			const int table = lua_gettop(lua);
			// What is no C function belongs to the engine's Lua library, which counts its arguments itself, or is a
			// type whose constructor does.
			if (lua_istable(lua, table))
			{
				lua_pushstring(lua, member.c_str());
				if (lua_rawget(lua, table) == LUA_TFUNCTION && lua_iscfunction(lua, -1) != 0)
				{
					LimitFunction(lua, *entry, *count);
					if (type == m_Types.end())
					{
						lua_setfield(lua, table, member.c_str());
					}
					else
					{
						luaL_getsubtable(lua, types, owner.c_str());
						lua_insert(lua, -2);
						lua_setfield(lua, -2, member.c_str());
					}
				}
			}
			lua_settop(lua, types);
		}
		for (const BoundType& type : m_Types)
		{
			luaL_getsubtable(lua, types, type.Name.c_str());
			const int functions = lua_gettop(lua);
			for (const std::string& metatable : type.Metatables)
			{
				if (lua_getfield(lua, LUA_REGISTRYINDEX, metatable.c_str()) == LUA_TTABLE)
				{
					ReplaceMembers(lua, functions);
					ReplaceIndex(lua, functions);
				}
				lua_settop(lua, functions);
			}
			// Vec3.Lerp: the global is an empty table that finds everything through its metatable.
			if (lua_getglobal(lua, type.Name.c_str()) == LUA_TTABLE && lua_getmetatable(lua, -1) != 0)
			{
				ReplaceIndex(lua, functions);
			}
			lua_settop(lua, types);
		}
		lua_settop(lua, top);
		for (const std::function<void()>& function : m_WhenBound)
		{
			function();
		}
	}
}
