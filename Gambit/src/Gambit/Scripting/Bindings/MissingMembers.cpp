#include "gbpch.h"

#include "Gambit/Scripting/Bindings/MissingMembers.h"

#include "Gambit/Core/ClosestNames.h"
#include "Gambit/Reflection/TypeRegistry.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/LuaBindings.h"

namespace Gambit::Bindings
{
	namespace
	{
		// The work of looking for a close name, in the units of CountScriptWork.
		constexpr size_t DescribeWork = 1000;

		// The key of the mark in the metatables of GuardMembers.
		constexpr char GuardMark = 0;

		// The documented members of a type or table, by their names alone.
		std::vector<std::string> ListMembers(const ApiRegistry& api, std::string_view owner)
		{
			std::vector<std::string> members;
			for (const ApiEntry* entry : api.GetEntries())
			{
				const std::string_view name = entry->Name;
				if (name.size() > owner.size() + 1 && name.starts_with(owner)
				    && (name[owner.size()] == '.' || name[owner.size()] == ':'))
				{
					members.emplace_back(name.substr(owner.size() + 1));
				}
			}
			return members;
		}

		// __index(object, key); its upvalues are the registry and the name of the owner.
		int MissingMemberIndex(lua_State* lua)
		{
			const auto& api = *static_cast<const ApiRegistry*>(lua_touserdata(lua, lua_upvalueindex(1)));
			return RaiseMissingMember(lua, api, lua_tostring(lua, lua_upvalueindex(2)), 2);
		}

		// __index(table, key) of GuardOwnKeys; its upvalue is the name of the owner. What could have been meant is
		// among the keys that the table holds.
		int MissingKeyIndex(lua_State* lua)
		{
			const std::string_view owner = lua_tostring(lua, lua_upvalueindex(1));
			{
				std::vector<std::string> keys;
				lua_pushnil(lua);
				while (lua_next(lua, 1) != 0)
				{
					lua_pop(lua, 1);
					if (lua_type(lua, -1) == LUA_TSTRING)
					{
						size_t size = 0;
						const char* text = lua_tolstring(lua, -1, &size);
						keys.emplace_back(text, size);
					}
				}
				// In an order that does not depend on the table's (D-011).
				std::ranges::sort(keys);
				gb_lua_count_work(lua, DescribeWork + keys.size());
				std::string message = lua_type(lua, 2) == LUA_TSTRING
					? std::format("{} has no member '{}'", owner, ShortenKey(lua_tostring(lua, 2)))
					: std::format("{}: its members are named by strings, got a {}", owner, GetLuaTypeName(lua, 2));
				if (lua_type(lua, 2) == LUA_TSTRING)
				{
					if (const std::vector<std::string> close = FindClosestNames(lua_tostring(lua, 2), keys, 1);
					    !close.empty())
					{
						message += std::format(" (did you mean '{}'?)", close.front());
					}
				}
				PushCallerLocation(lua);
				lua_pushlstring(lua, message.data(), message.size());
				lua_concat(lua, 2);
			}
			return lua_error(lua);
		}
	}

	std::string ShortenKey(std::string_view key)
	{
		constexpr size_t MaxLength = 64;
		std::string shortened(key.substr(0, MaxLength));
		if (key.size() > MaxLength)
		{
			shortened.append("...");
		}
		return shortened;
	}

	std::string DescribeMissingMember(lua_State* lua, const ApiRegistry& api, std::string_view owner, int key)
	{
		if (lua_type(lua, key) != LUA_TSTRING)
		{
			const std::string type = GetLuaTypeName(lua, key);
			return std::format(
				"{}: its members are named by strings, got {}{}", owner,
				lua_type(lua, key) == LUA_TUSERDATA || lua_isnoneornil(lua, key) ? "" : "a ", type);
		}
		size_t size = 0;
		const char* text = lua_tolstring(lua, key, &size);
		const std::string_view name(text, size);
		const std::string message = std::format("{} has no member '{}'", owner, ShortenKey(name));
		const bool isEntity = owner == "Entity";
		if (isEntity && GetScriptEngine(lua).GetTypeRegistry().FindComponent(name) != nullptr)
		{
			return message + std::format(" (a component is read with entity:Get(\"{}\"))", name);
		}
		if (const std::vector<std::string> close = FindClosestNames(name, ListMembers(api, owner), 1); !close.empty())
		{
			return message + std::format(" (did you mean '{}'?)", close.front());
		}
		return isEntity ? message + " (its components are read with entity:Get)" : message;
	}

	int RaiseMissingMember(lua_State* lua, const ApiRegistry& api, std::string_view owner, int key)
	{
		gb_lua_count_work(lua, DescribeWork);
		{
			const std::string message = DescribeMissingMember(lua, api, owner, key);
			PushCallerLocation(lua);
			lua_pushlstring(lua, message.data(), message.size());
			lua_concat(lua, 2);
		}
		return lua_error(lua);
	}

	void PushMissingMemberIndex(lua_State* lua, const ApiRegistry& api, std::string_view owner)
	{
		lua_pushlightuserdata(lua, const_cast<ApiRegistry*>(&api));
		lua_pushlstring(lua, owner.data(), owner.size());
		lua_pushcclosure(lua, &MissingMemberIndex, 2);
	}

	void GuardMembers(lua_State* lua, int table, const ApiRegistry& api, std::string_view owner)
	{
		table = lua_absindex(lua, table);
		luaL_checkstack(lua, 5, "guarding a table");
		if (luaL_newmetatable(lua, std::format("Gambit.Members.{}", owner).c_str()) != 0)
		{
			PushMissingMemberIndex(lua, api, owner);
			lua_setfield(lua, -2, "__index");
			lua_pushboolean(lua, 0);
			lua_setfield(lua, -2, "__metatable");
			lua_pushnil(lua);
			lua_setfield(lua, -2, "__name"); // luaL_newmetatable's: the table is no object of that name
			lua_pushboolean(lua, 1);
			lua_rawsetp(lua, -2, &GuardMark);
		}
		lua_setmetatable(lua, table);
	}

	void GuardOwnKeys(lua_State* lua, int table, std::string_view owner)
	{
		table = lua_absindex(lua, table);
		luaL_checkstack(lua, 5, "guarding a table");
		if (luaL_newmetatable(lua, std::format("Gambit.OwnKeys.{}", owner).c_str()) != 0)
		{
			lua_pushlstring(lua, owner.data(), owner.size());
			lua_pushcclosure(lua, &MissingKeyIndex, 1);
			lua_setfield(lua, -2, "__index");
			lua_pushboolean(lua, 0);
			lua_setfield(lua, -2, "__metatable");
			lua_pushnil(lua);
			lua_setfield(lua, -2, "__name"); // as for GuardMembers
			lua_pushboolean(lua, 1);
			lua_rawsetp(lua, -2, &GuardMark);
		}
		lua_setmetatable(lua, table);
	}

	bool IsMemberGuard(lua_State* lua, int index)
	{
		const bool guard = lua_rawgetp(lua, index, &GuardMark) != LUA_TNIL;
		lua_pop(lua, 1);
		return guard;
	}
}

namespace Gambit
{
	sol::table MakeResultTable(sol::state_view lua, std::string_view type, int members)
	{
		lua_State* state = lua.lua_state();
		sol::table table = lua.create_table(0, members);
		table.push(state);
		Bindings::GuardMembers(state, -1, *GetScriptEngine(state).GetSpecification().Api, type);
		lua_pop(state, 1);
		return table;
	}
}
