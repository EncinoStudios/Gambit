#pragma once

#include "Gambit/Scripting/LuaBindings.h"

#include <string_view>
#include <vector>

// What the engine's own binding translation units share (sol2-heavy, Scripting module only). Binders of other modules
// use Gambit/Scripting/LuaBindings.h.

namespace Gambit::Bindings
{
	// The Lua functions of a declared system.
	struct ScriptSystemFunctions
	{
		sol::function OnCreate; // may be empty
		sol::function OnUpdate;
		sol::function OnDestroy; // may be empty
	};

	// What an engine's scripts declared: the public descriptions plus the Lua values behind them (parallel vectors).
	struct ScriptDeclarations
	{
		std::vector<ScriptComponentDeclaration> Components;
		std::vector<ScriptSystemDeclaration> Systems;
		std::vector<ScriptSystemFunctions> SystemFunctions;
		std::vector<ScriptTestDeclaration> Tests;
		std::vector<sol::table> TestDefinitions;
	};

	// The declarations of an engine (ScriptEngine.cpp).
	[[nodiscard]] ScriptDeclarations& GetDeclarations(ScriptEngine& engine);

	// What systems receive as `world` (the World usertype); several translation units add its methods.
	struct ScriptWorld
	{
		ScriptEngine* Engine = nullptr;
	};

	// The registry key of the world object that systems receive (set by the World binder when the engine has a world).
	inline constexpr const char* WorldObjectKey = "Gambit.World";

	// The integer a Lua number holds: an integer, or a float with an integral value in the range of int64. Nothing for
	// other values. The same in every build configuration (sol2 checks number precision only with its safeties on).
	template<typename Object>
	[[nodiscard]] std::optional<int64_t> ToInteger(const Object& object)
	{
		if (object.get_type() != sol::type::number)
		{
			return std::nullopt;
		}
		lua_State* lua = object.lua_state();
		object.push(lua);
		int isInteger = 0;
		const lua_Integer integer = lua_tointegerx(lua, -1, &isInteger);
		lua_pop(lua, 1);
		return isInteger != 0 ? std::optional<int64_t>(integer) : std::nullopt;
	}

	// ---- Components (ComponentBindings.cpp) ----

	// The component type with this name; throws a ScriptException naming it when there is none.
	[[nodiscard]] const ComponentInfo& FindComponentType(ScriptEngine& engine, std::string_view name);
	// A proxy of the entity's component (the entity must have it).
	[[nodiscard]] sol::object
	MakeComponentProxy(sol::state_view lua, ScriptEngine& engine, UUID entity, const ComponentInfo& info);
	// Writes the fields that the table `values` names into the entity's component, each merged into its current value
	// (a struct changes only the members it names, D-055). Nil changes nothing. Throws a ScriptException (before any
	// change) for an unknown field or a value that does not fit, and for engine-managed components.
	void
	AssignComponentFields(ScriptEngine& engine, Entity entity, const ComponentInfo& info, const sol::object& values);

	// Converts a Lua value to a value of a field type (with `attributes` for enums, structs and asset types); `name`
	// names it in messages ("Spin.Speed") and `current` is the value it replaces (structs merge into it, D-055). Floats
	// must be finite and strings valid UTF-8. Throws a ScriptException.
	[[nodiscard]] FieldValue ConvertToField(
		ScriptEngine& engine, const sol::object& value, FieldType type, FieldType elementType,
		const FieldAttributes& attributes, std::string_view name, const FieldValue* current = nullptr);

	// ---- Entities (EntityBindings.cpp) ----

	[[nodiscard]] sol::object MakeEntityObject(sol::state_view lua, ScriptEngine& engine, UUID entity);
}
