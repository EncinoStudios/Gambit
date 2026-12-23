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
		std::vector<sol::lua_table> TestDefinitions;
	};

	// The declarations of an engine (ScriptEngine.cpp).
	[[nodiscard]] ScriptDeclarations& GetDeclarations(ScriptEngine& engine);

	// ---- Calls of the test runner (ScriptEngine.cpp) ----

	// While it exists, every call into Lua that the engine makes from inside the running call has a budget of its own,
	// and the running call gets its own back afterwards (the systems that run inside t:Tick).
	class ScopedIsolatedCalls
	{
	public:
		explicit ScopedIsolatedCalls(ScriptEngine& engine) noexcept;
		~ScopedIsolatedCalls();
		ScopedIsolatedCalls(const ScopedIsolatedCalls&) = delete;
		ScopedIsolatedCalls& operator=(const ScopedIsolatedCalls&) = delete;

	private:
		ScriptEngine& m_Engine;
		uint32_t m_Previous = 0;
	};

	// Spends the budget of the running call, so that the watchdog raises at every further instruction: a script cannot
	// catch its way out of it. `thread` is the thread that is running.
	void AbortRunningCall(ScriptEngine& engine, lua_State* thread) noexcept;
	// What the watchdog says then; whoever aborted the call knows why.
	inline constexpr const char* AbortedCallMessage = "the script has been stopped";
	// Whether the last (or running) outermost call went over its budget, even if the script caught the error.
	[[nodiscard]] bool IsCallBudgetExceeded(const ScriptEngine& engine) noexcept;
	// The work of all calls of the engine so far, in the units of ScriptLimits::InstructionsPerCall.
	[[nodiscard]] uint64_t GetTotalScriptWork(const ScriptEngine& engine) noexcept;

	// What systems receive as `world` (the World usertype); several translation units add its methods.
	struct ScriptWorld
	{
		ScriptEngine* Engine = nullptr;
	};

	// The registry key of the world object that systems receive (set by the World binder when the engine has a world).
	inline constexpr const char* WorldObjectKey = "Gambit.World";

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
}
