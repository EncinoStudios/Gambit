#include "gbpch.h"

#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/ApiSignature.h"
#include "Gambit/Scripting/Bindings/ArgumentTypes.h"
#include "Gambit/Scripting/Bindings/MissingMembers.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <algorithm>
#include <set>
#include <utility>

// The functions here run in place of C functions that sol2 (or the engine) made, whose data are their upvalues. They
// call the original directly, as the same Lua function with the same upvalues in front of their own: the call stack
// stays as it was, so that errors name the script line as before, and a call that succeeds does nothing more than
// before. Only when it has failed are its arguments compared with the documented signature (D-133).

namespace Gambit
{
	namespace
	{
		enum class CheckedKind : uint8_t
		{
			Call,     // a function, a method or a constructor
			Operator, // a metamethod of two values
			Assign    // __newindex of a type with properties
		};

		// The upvalue of a checked function: nothing to destroy. The registry outlives the engine, and its entries do
		// not move.
		struct CheckedFunction
		{
			lua_CFunction Function = nullptr;
			const ApiRegistry* Api = nullptr;
			const ApiEntry* Entry = nullptr; // of an operator or an assignment: of the type
			const char* Operation = nullptr; // of an operator: "add"
			int Count = -1;                  // the most arguments without the object; -1: the function counts them
			int Objects = 0;                 // 1 for a method or a constructor, whose object no message counts
			CheckedKind Kind = CheckedKind::Call;
		};

		// Whether the error that is flying was raised in the running function itself, not in a Lua function that it
		// called: only then are the values of the stack its arguments.
		bool IsRunning(lua_State* lua, const lua_Debug& frame)
		{
			lua_Debug running;
			return lua_getstack(lua, 0, &running) != 0 && running.i_ci == frame.i_ci;
		}

		// Raises the error message on top of the stack at the line of the script that called.
		int RaiseAtCaller(lua_State* lua)
		{
			PushCallerLocation(lua);
			lua_insert(lua, -2);
			lua_concat(lua, 2);
			return lua_error(lua);
		}

		// Pushes the message of D-133 when the arguments of the failed call are wrong.
		bool PushArgumentError(lua_State* lua, const CheckedFunction& checked, int given)
		{
			const std::string_view original =
				lua_type(lua, -1) == LUA_TSTRING ? std::string_view(lua_tostring(lua, -1)) : std::string_view();
			luaL_checkstack(lua, 6, "describing a script error");
			std::optional<std::string> message;
			switch (checked.Kind)
			{
				case CheckedKind::Call:
					message = Bindings::DescribeArgumentError(lua, *checked.Entry, given, checked.Objects, original);
					break;
				case CheckedKind::Operator:
					message = Bindings::DescribeOperatorError(lua, *checked.Entry, checked.Operation);
					break;
				case CheckedKind::Assign:
					message = Bindings::DescribeAssignmentError(lua, *checked.Api, checked.Entry->Name, original);
					break;
			}
			if (!message.has_value())
			{
				return false;
			}
			lua_pushlstring(lua, message->data(), message->size());
			return true;
		}

		template<int UpvalueCount>
		int CallChecked(lua_State* lua)
		{
			const auto& checked =
				*static_cast<const CheckedFunction*>(lua_touserdata(lua, lua_upvalueindex(UpvalueCount + 1)));
			int given = lua_gettop(lua);
			while (given > 0 && lua_isnil(lua, given))
			{
				--given; // nil is how Lua says "not given"
			}
			if (checked.Count >= 0 && given > checked.Count + checked.Objects)
			{
				lua_pushfstring(
					lua, "%s: takes at most %d argument%s, got %d", checked.Entry->Name.c_str(), checked.Count,
					checked.Count == 1 ? "" : "s", given - checked.Objects);
				return RaiseAtCaller(lua);
			}
			lua_Debug frame;
			lua_getstack(lua, 0, &frame);
			try
			{
				return checked.Function(lua);
			}
			catch (...)
			{
				// Lua's errors are C++ exceptions (D-091). Every other one goes on as it is.
				if (!IsRunning(lua, frame) || !PushArgumentError(lua, checked, given))
				{
					throw;
				}
			}
			return RaiseAtCaller(lua);
		}

		// The same for the metamethod of an operator or an assignment. Those run no Lua, so that an error is their own,
		// and the arguments are not counted: a successful assignment pays for one more C call only.
		template<int UpvalueCount>
		int CallMetamethodChecked(lua_State* lua)
		{
			const auto& checked =
				*static_cast<const CheckedFunction*>(lua_touserdata(lua, lua_upvalueindex(UpvalueCount + 1)));
			try
			{
				return checked.Function(lua);
			}
			catch (...)
			{
				if (!PushArgumentError(lua, checked, 0))
				{
					throw;
				}
			}
			return RaiseAtCaller(lua);
		}

		// The upvalue of a checked `__index`, like CheckedFunction.
		struct CheckedIndex
		{
			lua_CFunction Function = nullptr;
			const ApiRegistry* Api = nullptr;
			const ApiEntry* Type = nullptr; // null: `Function` answers for every member itself
			bool IsType = false;            // of the type (`Vec3.Lerp`), not of its objects
		};

		// `__index` of a type with properties. sol2's own function would make a new closure of the unchecked method,
		// and answer nil for what is not there: it is asked for the values of properties only. The table before the
		// last upvalue has the checked functions, `true` for the documented properties and `false` for what is
		// undocumented.
		template<int UpvalueCount>
		int IndexChecked(lua_State* lua)
		{
			const auto& checked =
				*static_cast<const CheckedIndex*>(lua_touserdata(lua, lua_upvalueindex(UpvalueCount + 2)));
			int member = LUA_TNIL;
			bool isProperty = false;
			if (lua_type(lua, 2) == LUA_TSTRING)
			{
				lua_pushvalue(lua, 2);
				member = lua_rawget(lua, lua_upvalueindex(UpvalueCount + 1));
				if (member == LUA_TFUNCTION)
				{
					return 1;
				}
				isProperty = lua_toboolean(lua, -1) != 0;
				lua_pop(lua, 1);
			}
			if (checked.Type == nullptr || (member != LUA_TNIL && !(isProperty && checked.IsType)))
			{
				return checked.Function(lua);
			}
			if (isProperty)
			{
				const char* type = checked.Type->Name.c_str();
				lua_pushfstring(
					lua, "%s.%s is a property of an object, not of the type %s", type, lua_tostring(lua, 2), type);
				return RaiseAtCaller(lua);
			}
			return Bindings::RaiseMissingMember(lua, *checked.Api, checked.Type->Name, 2);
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
		constexpr Wrappers MakeMetamethodCallers(std::integer_sequence<int, Count...>)
		{
			return { &CallMetamethodChecked<Count>... };
		}
		template<int... Count>
		constexpr Wrappers MakeIndexers(std::integer_sequence<int, Count...>)
		{
			return { &IndexChecked<Count>... };
		}
		constexpr Wrappers Callers = MakeCallers(Counts);
		constexpr Wrappers MetamethodCallers = MakeMetamethodCallers(Counts);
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
		void CheckFunction(lua_State* lua, CheckedFunction checked)
		{
			const int function = lua_gettop(lua);
			const size_t upvalues = PushUpvalues(lua, function);
			checked.Function = lua_tocfunction(lua, function);
			new (lua_newuserdatauv(lua, sizeof(CheckedFunction), 0)) CheckedFunction(checked);
			const Wrappers& wrappers = checked.Kind == CheckedKind::Call ? Callers : MetamethodCallers;
			lua_pushcclosure(lua, wrappers[upvalues], static_cast<int>(upvalues) + 1);
			lua_replace(lua, function);
		}

		// Checks the C function under `name` in the table at `table`, if there is one.
		void CheckMember(lua_State* lua, int table, const char* name, const CheckedFunction& checked)
		{
			lua_pushstring(lua, name);
			if (lua_rawget(lua, table) == LUA_TFUNCTION && lua_iscfunction(lua, -1) != 0)
			{
				CheckFunction(lua, checked);
				lua_pushstring(lua, name);
				lua_insert(lua, -2);
				lua_rawset(lua, table);
				return;
			}
			lua_pop(lua, 1);
		}

		// Adds what the metatable on top of the stack has and nothing documents to the table at `members`: reading it
		// is no miss. Not what sol2 would find there too, the metamethods and its own `new`. A property is a function
		// there like a method: where a type has some, `false` says that sol2 must be asked.
		void AddUndocumentedMembers(lua_State* lua, int members, bool hasProperties)
		{
			const int metatable = lua_gettop(lua);
			lua_pushnil(lua);
			while (lua_next(lua, metatable) != 0)
			{
				const std::string_view name =
					lua_type(lua, -2) == LUA_TSTRING ? std::string_view(lua_tostring(lua, -2)) : std::string_view("__");
				if (lua_isfunction(lua, -1) && !name.starts_with("__") && name != "new")
				{
					lua_pushvalue(lua, -2);
					if (lua_rawget(lua, members) == LUA_TNIL)
					{
						lua_pushvalue(lua, -3);
						if (hasProperties)
						{
							lua_pushboolean(lua, 0);
						}
						else
						{
							lua_pushvalue(lua, -3);
						}
						lua_rawset(lua, members);
					}
					lua_pop(lua, 1);
				}
				lua_pop(lua, 1);
			}
		}

		// Puts the checked functions of the table at `members` into the metatable on top of the stack.
		void ReplaceMembers(lua_State* lua, int members)
		{
			const int metatable = lua_gettop(lua);
			lua_pushnil(lua);
			while (lua_next(lua, members) != 0)
			{
				if (lua_isfunction(lua, -1))
				{
					lua_pushvalue(lua, -2);
					lua_insert(lua, -2);
					lua_rawset(lua, metatable);
				}
				else
				{
					lua_pop(lua, 1);
				}
			}
		}

		// Makes the `__index` of the metatable on top of the stack find the checked functions of the table at `members`
		// first and raise an error for what the type does not have (D-137).
		void ReplaceIndex(lua_State* lua, int members, CheckedIndex checked)
		{
			const int metatable = lua_gettop(lua);
			lua_pushliteral(lua, "__index");
			lua_pushvalue(lua, -1);
			const int kind = lua_rawget(lua, metatable);
			const int index = lua_gettop(lua);
			if (kind == LUA_TFUNCTION && lua_iscfunction(lua, index) != 0)
			{
				const size_t upvalues = PushUpvalues(lua, index);
				lua_pushvalue(lua, members);
				checked.Function = lua_tocfunction(lua, index);
				new (lua_newuserdatauv(lua, sizeof(CheckedIndex), 0)) CheckedIndex(checked);
				lua_pushcclosure(lua, Indexers[upvalues], static_cast<int>(upvalues) + 2);
				lua_replace(lua, index);
				lua_rawset(lua, metatable);
			}
			else if (kind == LUA_TTABLE && checked.Type != nullptr)
			{
				// A type without properties: Lua finds its functions in the table itself.
				lua_pushvalue(lua, members);
				Bindings::GuardMembers(lua, -1, *checked.Api, checked.Type->Name);
				lua_replace(lua, index);
				lua_rawset(lua, metatable);
			}
			lua_settop(lua, metatable);
		}

		// The names that belong to a type or a table: "Vec3.x" and "Vec3:Dot" to "Vec3"; empty for a global.
		std::string_view OwnerOf(const ApiEntry& entry)
		{
			const size_t separator = entry.Name.find_first_of(".:");
			return std::string_view(entry.Name).substr(0, separator == std::string::npos ? 0 : separator);
		}

		// The operators and assignments of the objects of a type, in the metatable on top of the stack.
		void CheckMetamethods(lua_State* lua, const ApiRegistry& api, const ApiEntry& type)
		{
			const int metatable = lua_gettop(lua);
			for (const char* operation : { "add", "sub", "mul", "div" })
			{
				CheckMember(
					lua, metatable, std::format("__{}", operation).c_str(),
					CheckedFunction{
						.Api = &api, .Entry = &type, .Operation = operation, .Kind = CheckedKind::Operator });
			}
			CheckMember(
				lua, metatable, "__newindex",
				CheckedFunction{ .Api = &api, .Entry = &type, .Kind = CheckedKind::Assign });
		}
	}

	void ScriptBindingContext::Finish(const ApiRegistry& api)
	{
		lua_State* lua = m_Lua.lua_state();
		const int top = lua_gettop(lua);
		// The members of each type: its checked functions, and `true` for its properties.
		const int types = top + 1;
		lua_newtable(lua);
		std::vector<const ApiEntry*> constructors;
		std::set<std::string_view> withProperties;
		for (const ApiEntry* entry : api.GetEntries())
		{
			const std::string_view owner = OwnerOf(*entry);
			const char* member = entry->Name.c_str() + (owner.empty() ? 0 : owner.size() + 1);
			const auto type = std::ranges::find(m_Types, owner, &BoundType::Name);
			if (entry->Kind == ApiEntryKind::Type && ParseApiSignature(*entry).Callable)
			{
				constructors.push_back(entry);
			}
			if (entry->Kind != ApiEntryKind::Function && entry->Kind != ApiEntryKind::Method)
			{
				if (type != m_Types.end())
				{
					withProperties.insert(owner);
					luaL_getsubtable(lua, types, type->Name.c_str());
					lua_pushboolean(lua, 1);
					lua_setfield(lua, -2, member);
					lua_settop(lua, types);
				}
				continue;
			}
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
				lua_getglobal(lua, std::string(owner).c_str());
			}
			const int table = lua_gettop(lua);
			// What is no C function belongs to the engine's Lua library, which checks its arguments itself, or is a
			// type whose constructor is checked below.
			if (lua_istable(lua, table))
			{
				lua_pushstring(lua, member);
				if (lua_rawget(lua, table) == LUA_TFUNCTION && lua_iscfunction(lua, -1) != 0)
				{
					const std::optional<size_t> count = GetMaxArgumentCount(*entry);
					CheckFunction(
						lua,
						CheckedFunction{ .Api = &api,
					                     .Entry = entry,
					                     .Count = count ? static_cast<int>(*count) : -1,
					                     .Objects = entry->Kind == ApiEntryKind::Method ? 1 : 0 });
					if (type != m_Types.end())
					{
						luaL_getsubtable(lua, types, type->Name.c_str());
						lua_replace(lua, table);
					}
					lua_setfield(lua, table, member);
				}
			}
			lua_settop(lua, types);
		}
		// `Vec3(1, 2, 3)`: the __call of the global's metatable, whose object is the global itself.
		for (const ApiEntry* entry : constructors)
		{
			if (lua_getglobal(lua, entry->Name.c_str()) == LUA_TTABLE && lua_getmetatable(lua, -1) != 0)
			{
				CheckMember(
					lua, lua_gettop(lua), "__call", CheckedFunction{ .Api = &api, .Entry = entry, .Objects = 1 });
			}
			lua_settop(lua, types);
		}
		for (const BoundType& type : m_Types)
		{
			luaL_getsubtable(lua, types, type.Name.c_str());
			const int members = lua_gettop(lua);
			const ApiEntry* entry = api.Find(type.Name);
			for (const std::string& metatable : type.Metatables)
			{
				if (lua_getfield(lua, LUA_REGISTRYINDEX, metatable.c_str()) == LUA_TTABLE)
				{
					// What Lua's own errors and tostring call a value of this type, instead of its C++ name.
					lua_pushstring(lua, type.Name.c_str());
					lua_setfield(lua, -2, "__name");
					// sol2 looks members up with a function only where there are properties, or where the type brings
					// its own `__index`.
					const bool asks = lua_getfield(lua, -1, "__index") == LUA_TFUNCTION;
					lua_pop(lua, 1);
					const bool answersItself = asks && !withProperties.contains(type.Name);
					AddUndocumentedMembers(lua, members, asks);
					ReplaceMembers(lua, members);
					ReplaceIndex(lua, members, CheckedIndex{ .Api = &api, .Type = answersItself ? nullptr : entry });
					if (entry != nullptr)
					{
						CheckMetamethods(lua, api, *entry);
					}
				}
				lua_settop(lua, members);
			}
			// Vec3.Lerp: the global is an empty table that finds everything through its metatable.
			if (lua_getglobal(lua, type.Name.c_str()) == LUA_TTABLE && lua_getmetatable(lua, -1) != 0)
			{
				ReplaceIndex(lua, members, CheckedIndex{ .Api = &api, .Type = entry, .IsType = true });
			}
			lua_settop(lua, types);
		}
		lua_settop(lua, top);
		for (const std::function<void()>& function : m_WhenBound)
		{
			function();
		}
	}

	void ScriptBindingContext::GuardTables(const ApiRegistry& api)
	{
		lua_State* lua = m_Lua.lua_state();
		for (const ApiEntry* entry : api.GetEntries())
		{
			// A table of constants that raises for unknown names itself has a metatable.
			if ((entry->Kind == ApiEntryKind::Table || entry->Kind == ApiEntryKind::Constant)
			    && OwnerOf(*entry).empty())
			{
				if (lua_getglobal(lua, entry->Name.c_str()) == LUA_TTABLE)
				{
					if (lua_getmetatable(lua, -1) == 0)
					{
						Bindings::GuardMembers(lua, -1, api, entry->Name);
					}
					else
					{
						lua_pop(lua, 1);
					}
				}
				lua_pop(lua, 1);
			}
		}
	}
}
