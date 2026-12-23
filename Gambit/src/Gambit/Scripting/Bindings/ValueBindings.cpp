#include "gbpch.h"

#include "Gambit/Scripting/Bindings/BindingSupport.h"
#include "Gambit/Scripting/Bindings/CoreBindings.h"
#include "Gambit/Scripting/LuaBindings.h"

// Plain data between Lua and the engine (ScriptValue). Only the raw Lua API is used here (lua_next, lua_to*), which
// never raises an error, so C++ objects may live across the calls. Reading a bound value whose field is gone throws a
// ScriptException, which ReadScriptValue turns into an error.

namespace Gambit::Bindings
{
	namespace
	{
		template<typename T>
		bool IsUserdataOf(lua_State* lua, int index)
		{
			return sol::stack::check<T>(lua, index, &sol::no_panic);
		}

		// The work of copying a value to the engine (CountScriptWork).
		constexpr uint64_t CopyWork = 16;

		// What a conversion has read so far. A table that is referenced many times is copied as often, so a small Lua
		// value can stand for more data than there is memory: the size is bounded, not only the depth.
		struct Extent
		{
			ScriptEngine& Engine;
			size_t Values = 0;
			size_t TextBytes = 0;
		};

		Result<ScriptValue> Read(Extent& extent, lua_State* lua, int index, size_t depth);

		Result<ScriptValue> ReadTable(Extent& extent, lua_State* lua, int index, size_t depth)
		{
			if (depth >= ScriptValue::MaxDepth)
			{
				return Error::Format(
					"tables are nested deeper than {} levels (or contain themselves): not plain data",
					ScriptValue::MaxDepth);
			}
			// lua_next needs the key and the value on the stack, at every level of nesting.
			if (lua_checkstack(lua, 3) == 0)
			{
				return Error("the Lua stack is full: the table is nested too deeply");
			}
			ScriptTable entries;
			lua_pushnil(lua);
			while (lua_next(lua, index) != 0)
			{
				Result<ScriptValue> key = Read(extent, lua, lua_absindex(lua, -2), depth + 1);
				if (key && !ScriptValue::IsValidKey(*key))
				{
					key = Error::Format("a table key of type {} is not plain data", GetLuaTypeName(lua, -2));
				}
				Result<ScriptValue> value =
					key ? Read(extent, lua, lua_absindex(lua, -1), depth + 1) : Result<ScriptValue>(key.GetError());
				if (!value)
				{
					lua_pop(lua, 2);
					return value;
				}
				entries.push_back(ScriptTableEntry{ std::move(*key), std::move(*value) });
				lua_pop(lua, 1);
			}
			std::ranges::sort(entries, ScriptValue::CompareKeys, &ScriptTableEntry::Key);
			return ScriptValue(std::move(entries));
		}

		Result<ScriptValue> Read(Extent& extent, lua_State* lua, int index, size_t depth)
		{
			CountScriptWork(extent.Engine, CopyWork);
			if (++extent.Values > ScriptValue::MaxValues)
			{
				return Error::Format("more than {} values", ScriptValue::MaxValues);
			}
			switch (lua_type(lua, index))
			{
				case LUA_TNONE:
				case LUA_TNIL:
					return ScriptValue();
				case LUA_TBOOLEAN:
					return ScriptValue(lua_toboolean(lua, index) != 0);
				case LUA_TNUMBER:
					if (lua_isinteger(lua, index) != 0)
					{
						return ScriptValue(static_cast<int64_t>(lua_tointeger(lua, index)));
					}
					return ScriptValue(static_cast<double>(lua_tonumber(lua, index)));
				case LUA_TSTRING:
				{
					size_t size = 0;
					const char* text = lua_tolstring(lua, index, &size);
					CountScriptWork(extent.Engine, size / 4);
					if (size > ScriptValue::MaxTextBytes - extent.TextBytes)
					{
						return Error::Format("more than {} bytes of strings", ScriptValue::MaxTextBytes);
					}
					extent.TextBytes += size;
					return ScriptValue(std::string(text, size));
				}
				case LUA_TTABLE:
					return ReadTable(extent, lua, index, depth);
				case LUA_TUSERDATA:
					if (IsUserdataOf<ScriptVec2>(lua, index))
					{
						return ScriptValue(sol::stack::get<ScriptVec2&>(lua, index).Get());
					}
					if (IsUserdataOf<ScriptVec3>(lua, index))
					{
						return ScriptValue(sol::stack::get<ScriptVec3&>(lua, index).Get());
					}
					if (IsUserdataOf<ScriptVec4>(lua, index))
					{
						return ScriptValue(sol::stack::get<ScriptVec4&>(lua, index).Get());
					}
					if (IsUserdataOf<ScriptQuat>(lua, index))
					{
						return ScriptValue(sol::stack::get<ScriptQuat&>(lua, index).Get());
					}
					if (IsUserdataOf<ScriptColor>(lua, index))
					{
						return ScriptValue(ScriptColorValue{ sol::stack::get<ScriptColor&>(lua, index).Get() });
					}
					if (IsUserdataOf<ScriptEntity>(lua, index))
					{
						return ScriptValue(ScriptEntityValue{ sol::stack::get<ScriptEntity&>(lua, index).Id });
					}
					break;
				default:
					break;
			}
			return Error::Format("a value of type {} is not plain data", GetLuaTypeName(lua, index));
		}
	}

	void PushScriptValue(lua_State* lua, const ScriptValue& value)
	{
		luaL_checkstack(lua, 3, "a value nested too deeply");
		std::visit(
			[lua]<typename T>(const T& data) {
				if constexpr (std::is_same_v<T, std::monostate>)
				{
					lua_pushnil(lua);
				}
				else if constexpr (std::is_same_v<T, bool>)
				{
					lua_pushboolean(lua, data ? 1 : 0);
				}
				else if constexpr (std::is_same_v<T, int64_t>)
				{
					lua_pushinteger(lua, data);
				}
				else if constexpr (std::is_same_v<T, double>)
				{
					lua_pushnumber(lua, data);
				}
				else if constexpr (std::is_same_v<T, std::string>)
				{
					lua_pushlstring(lua, data.data(), data.size());
				}
				else if constexpr (std::is_same_v<T, glm::vec2>)
				{
					sol::stack::push(lua, ScriptVec2{ data });
				}
				else if constexpr (std::is_same_v<T, glm::vec3>)
				{
					sol::stack::push(lua, ScriptVec3{ data });
				}
				else if constexpr (std::is_same_v<T, glm::vec4>)
				{
					sol::stack::push(lua, ScriptVec4{ data });
				}
				else if constexpr (std::is_same_v<T, glm::quat>)
				{
					sol::stack::push(lua, ScriptQuat{ data });
				}
				else if constexpr (std::is_same_v<T, ScriptColorValue>)
				{
					sol::stack::push(lua, ScriptColor{ data.Rgba });
				}
				else if constexpr (std::is_same_v<T, ScriptEntityValue>)
				{
					sol::stack::push(lua, ScriptEntity{ &GetScriptEngine(lua), data.Id });
				}
				else
				{
					static_assert(std::is_same_v<T, ScriptTable>);
					// The sequence goes to the array part, so that pairs visits it in order.
					int sequence = 0;
					for (const ScriptTableEntry& entry : data)
					{
						const int64_t* key = std::get_if<int64_t>(&entry.Key.Data);
						sequence += key != nullptr && *key == sequence + 1 ? 1 : 0;
					}
					lua_createtable(lua, sequence, static_cast<int>(data.size()) - sequence);
					for (const ScriptTableEntry& entry : data)
					{
						PushScriptValue(lua, entry.Key);
						PushScriptValue(lua, entry.Value);
						lua_rawset(lua, -3);
					}
				}
			},
			value.Data);
	}

	Result<ScriptValue> ReadScriptValue(lua_State* lua, int index)
	{
		const int top = lua_gettop(lua);
		try
		{
			Extent extent{ GetScriptEngine(lua) };
			return Read(extent, lua, lua_absindex(lua, index), 0);
		}
		catch (const ScriptException& exception) // a bound value whose entity is gone, or too much work
		{
			lua_settop(lua, top);
			return Error(exception.what());
		}
	}
}
