#pragma once

// The API for binders: the code that adds a module's functions and types to the Lua state of every ScriptEngine
// (ApiRegistry::RegisterBinder). This is the one public header that includes sol2, which compiles slowly: include it
// only in the translation units that bind (Scripting/Bindings/*.cpp, a module's own LuaBindings.cpp).

#include "Gambit/Asset/Asset.h"
#include "Gambit/Core/Base.h"
#include "Gambit/Core/UUID.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/Reflection/ComponentInfo.h"
#include "Gambit/Reflection/FieldType.h"
#include "Gambit/Scripting/ScriptEngine.h"

// GCC (Release) reports -Warray-bounds inside sol2 (stack_field.hpp) for string keys once it is inlined into a binding:
// a false positive, silenced for sol2's own code only.
#if defined(__GNUC__) && !defined(__clang__)
#	pragma GCC diagnostic push
#	pragma GCC diagnostic ignored "-Warray-bounds"
#endif
#include <sol/sol.hpp>
#if defined(__GNUC__) && !defined(__clang__)
#	pragma GCC diagnostic pop
#endif

#include <array>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace Gambit
{
	// The error a binding raises for bad script input. sol2 catches it where Lua called into C++ and raises it as a Lua
	// error whose message starts with the location of the calling script line ("Scripts/Spin.lua:12: ..."). Never let
	// it escape anywhere else: only throw it from functions that Lua calls.
	class ScriptException final : public std::runtime_error
	{
	public:
		using std::runtime_error::runtime_error;
	};

	template<typename... Args>
	[[noreturn]] void ThrowScriptError(std::format_string<Args...> format, Args&&... args)
	{
		throw ScriptException(std::format(format, std::forward<Args>(args)...));
	}

	// What a message calls the value at `index`: Lua's name of its type ("string", "nil"), and of an object of the
	// engine its type with an article ("a Vec3", "an Entity"). Never a C++ name (D-133).
	[[nodiscard]] std::string GetLuaTypeName(lua_State* lua, int index);
	template<typename Object>
	[[nodiscard]] std::string GetLuaTypeName(const Object& object)
	{
		lua_State* lua = object.lua_state();
		object.push(lua);
		std::string name = GetLuaTypeName(lua, -1);
		lua_pop(lua, 1);
		return name;
	}

	// An optional argument of a binding, taken as a sol::object parameter: nothing when it is nil or absent, the value
	// when it is a T, and a script error that names it otherwise (`what`: "Entity:SetParent: parent", `expected`: "an
	// Entity"). Prefer this to a sol::optional<T> parameter, which takes a value of the wrong type for a missing one.
	template<typename T>
	[[nodiscard]] std::optional<T>
	GetOptionalArgument(const sol::object& value, std::string_view what, std::string_view expected)
	{
		if (!value.valid())
		{
			return std::nullopt;
		}
		if (!value.is<T>())
		{
			ThrowScriptError("{}: expected {} or nil, got {}", what, expected, GetLuaTypeName(value));
		}
		return value.as<T>();
	}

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

	// The metamethod `==` of a usertype: values of different types are not equal (sol2 would raise an error for them).
	template<typename T, typename Compare>
	[[nodiscard]] auto EqualTo(Compare compare)
	{
		return [compare](sol::stack_object a, sol::stack_object b) {
			return a.is<T>() && b.is<T>() && compare(a.as<const T&>(), b.as<const T&>());
		};
	}

	// Adds the work a binding does to what the running script call has done (ScriptLimits::InstructionsPerCall counts
	// it); a unit is about as long as a VM instruction. Throws a ScriptException when the budget is spent. Needed where
	// one call from Lua can do much more than a few hundred units, such as one that copies or creates as much as its
	// arguments say. Does nothing outside script calls.
	void CountScriptWork(ScriptEngine& engine, uint64_t units);

	// The engine that owns a Lua state (its threads included).
	[[nodiscard]] ScriptEngine& GetScriptEngine(lua_State* state) noexcept;

	// Where the innermost script function on the call stack is running: the script line that called into C++. Empty
	// when no script function is running.
	[[nodiscard]] ScriptLocation GetCallerLocation(lua_State* state);

	// Pushes that location for the front of an error message ("Scripts/Spin.lua:12: "), or "" when there is none. What
	// is between the script and the running function is skipped: `pcall`, and the engine's Lua library (Gambit/Lua).
	void PushCallerLocation(lua_State* state);

	// A table that a function returns as the documented type `type` ("RayHit"), for `members` entries. Scripts use it
	// like any table, but reading a key that the type does not have is an error (D-137), as it is for objects.
	[[nodiscard]] sol::table MakeResultTable(sol::state_view lua, std::string_view type, int members);

	// Where a value that a component proxy handed out lives: a field of a component of an entity and, inside it, the
	// struct fields and array elements to follow. Proxies keep the binding instead of a pointer and resolve it on every
	// access, so they never dangle: a proxy whose entity, component or element is gone raises a clear error.
	struct FieldBinding
	{
		static constexpr size_t MaxDepth = 8;

		ScriptEngine* Engine = nullptr;
		UUID Entity;
		ComponentId Component = 0;
		// Path[0] is the index of the component's field; each further entry the index of a struct field or of an array
		// element (from 0) inside the value reached so far.
		std::array<uint32_t, MaxDepth> Path{};
		uint8_t Depth = 0; // entries of Path in use; 0 is the component itself
	};

	// The current value at a binding (Depth >= 1). Throws a ScriptException when the binding is stale.
	[[nodiscard]] FieldValue ReadBinding(const FieldBinding& binding);
	// Replaces the value at a binding (Depth >= 1); `value` must hold the alternative of the bound value's type. Throws
	// a ScriptException when the binding is stale or the value does not fit (a float that is not finite, ...).
	void WriteBinding(const FieldBinding& binding, const FieldValue& value);

	// The math values of the script API (Vec2, Vec3, Vec4, Quat, Color, Mat4), as sol2 usertypes. Functions that take
	// one read it with Get(). A color is a vec4 under a type of its own (ScriptColorTag), so Lua tells colors from
	// vectors. A value that a component field returned is bound to the field: reading it reads the field, and
	// assigning a component (`transform.Translation.x = 5`) writes through. Arithmetic yields plain values.
	struct ScriptColorTag
	{};

	template<typename T, typename Tag = void>
	struct ScriptMathValue
	{
		static constexpr bool IsColor = std::is_same_v<Tag, ScriptColorTag>;

		T Value{};
		Ref<const FieldBinding> Binding; // null for plain values

		ScriptMathValue() = default;
		explicit ScriptMathValue(const T& value, Ref<const FieldBinding> binding = nullptr)
			: Value(value), Binding(std::move(binding))
		{}

		[[nodiscard]] T Get() const
		{
			if (Binding == nullptr)
			{
				return Value;
			}
			const FieldValue current = ReadBinding(*Binding);
			if constexpr (IsColor)
			{
				if (const glm::vec3* rgb = std::get_if<glm::vec3>(&current); rgb != nullptr)
				{
					return glm::vec4(*rgb, 1.0f); // a Color3 field
				}
			}
			const T* stored = std::get_if<T>(&current);
			if (stored == nullptr)
			{
				throw ScriptException("the field this value is bound to changed its type");
			}
			return *stored;
		}

		// Assigns component `index` (x, y, z, w or r, g, b, a), through to the field when bound.
		void SetComponent(int index, float component)
		{
			if (Binding == nullptr)
			{
				Value[index] = component;
				return;
			}
			FieldValue current = ReadBinding(*Binding);
			if constexpr (IsColor)
			{
				if (glm::vec3* rgb = std::get_if<glm::vec3>(&current); rgb != nullptr)
				{
					if (index == 3)
					{
						throw ScriptException("the color is a Color3 field: it has no alpha");
					}
					(*rgb)[index] = component;
					WriteBinding(*Binding, current);
					return;
				}
			}
			T* stored = std::get_if<T>(&current);
			if (stored == nullptr)
			{
				throw ScriptException("the field this value is bound to changed its type");
			}
			(*stored)[index] = component;
			WriteBinding(*Binding, current);
		}
	};

	using ScriptVec2 = ScriptMathValue<glm::vec2>;
	using ScriptVec3 = ScriptMathValue<glm::vec3>;
	using ScriptVec4 = ScriptMathValue<glm::vec4>;
	using ScriptQuat = ScriptMathValue<glm::quat>;
	using ScriptColor = ScriptMathValue<glm::vec4, ScriptColorTag>;

	// A matrix is never bound: no field holds one.
	struct ScriptMat4
	{
		glm::mat4 Value{ 1.0f };

		ScriptMat4() = default;
		explicit ScriptMat4(const glm::mat4& value)
			: Value(value)
		{}

		[[nodiscard]] const glm::mat4& Get() const noexcept { return Value; }
	};

	// An entity of the engine's world as Lua sees it (the Entity usertype): by UUID, so a handle never dangles.
	struct ScriptEntity
	{
		ScriptEngine* Engine = nullptr;
		UUID Id;
	};

	// The live entity of a script handle; throws a ScriptException that names it when it no longer exists or belongs to
	// another engine than `engine`.
	[[nodiscard]] Entity ResolveEntity(ScriptEngine& engine, const ScriptEntity& entity);

	// The Entity object of a UUID (the entity may not exist: the object checks when it is used).
	[[nodiscard]] sol::object MakeEntityObject(sol::state_view lua, ScriptEngine& engine, UUID entity);

	// Converts a Lua value to a value of a field type (with `attributes` for enums, structs and asset types); `name`
	// names it in messages ("Spin.Speed") and `current` is the value it replaces (structs merge into it, D-055). Floats
	// must be finite and strings valid UTF-8. Throws a ScriptException.
	[[nodiscard]] FieldValue ConvertToField(
		ScriptEngine& engine, const sol::object& value, FieldType type, FieldType elementType,
		const FieldAttributes& attributes, std::string_view name, const FieldValue* current = nullptr);

	// The asset that `reference` names, by its project path or its handle ("0x..."), loaded now. Throws a
	// ScriptException that names `function` when there is none, it cannot be loaded or it is of another type.
	[[nodiscard]] Ref<Asset>
	RequireAsset(ScriptEngine& engine, AssetType type, std::string_view reference, std::string_view function);

	template<typename T>
	[[nodiscard]] Ref<T> RequireAsset(ScriptEngine& engine, std::string_view reference, std::string_view function)
	{
		return std::static_pointer_cast<T>(RequireAsset(engine, T::StaticType, reference, function));
	}

	// What a binder works with: the engine whose state it fills, the state, and the global table.
	class ScriptBindingContext
	{
	public:
		explicit ScriptBindingContext(ScriptEngine& engine)
			: m_Engine(engine), m_Lua(engine.GetLuaState())
		{}

		[[nodiscard]] ScriptEngine& GetEngine() const noexcept { return m_Engine; }
		[[nodiscard]] sol::state_view& GetLua() noexcept { return m_Lua; }
		[[nodiscard]] sol::table GetGlobals() { return m_Lua.globals(); }

		// A type of objects that scripts see as the global `name`. Use it instead of sol2's new_usertype, so that the
		// calls of its methods are checked and members that it does not have are errors (Finish). A type that answers
		// for its members itself (a `__index` of its own) documents no properties and raises for the names it does not
		// know.
		template<typename T, typename... Members>
		sol::usertype<T> NewType(const std::string& name, Members&&... members)
		{
			m_Types.push_back({ name,
			                    { sol::usertype_traits<T>::metatable(), sol::usertype_traits<const T>::metatable(),
			                      sol::usertype_traits<T*>::metatable(), sol::usertype_traits<const T*>::metatable(),
			                      sol::usertype_traits<sol::d::u<T>>::metatable() } });
			return m_Lua.new_usertype<T>(name, std::forward<Members>(members)...);
		}

		// Calls `function` when the functions of all binders are the ones that scripts will see: for a binder that
		// looks at them.
		void WhenBound(std::function<void()> function) { m_WhenBound.push_back(std::move(function)); }

		// After all binders have run: makes every documented function and method refuse the arguments that it does not
		// take (D-129), which sol2 would drop, and every type the members that it does not have (D-137), and calls what
		// waits for it (WhenBound).
		void Finish(const ApiRegistry& api);
		// After the engine's Lua library has loaded: makes the documented tables ("Physics", "StateMachine") refuse the
		// members that they do not have (D-137).
		void GuardTables(const ApiRegistry& api);

	private:
		struct BoundType
		{
			std::string Name;
			// Their keys in the Lua registry: of values, constant values, pointers to either, and owning pointers.
			std::array<std::string, 5> Metatables;
		};

		ScriptEngine& m_Engine;
		sol::state_view m_Lua;
		std::vector<BoundType> m_Types;
		std::vector<std::function<void()>> m_WhenBound;
	};

	// Calls the function below `argumentCount` arguments on top of the stack in protected mode, under the engine's
	// limits, and leaves `resultCount` results (LUA_MULTRET: all of them) in its place. An error is recorded with its
	// location (ScriptEngine::GetErrors) when `record` is true, logged, and returned; the stack then holds nothing in
	// place of the function and its arguments. `context` names what runs ("SpinSystem.OnUpdate").
	[[nodiscard]] Result<void> CallScriptFunction(
		ScriptEngine& engine, int argumentCount, int resultCount, std::string_view context, bool record = true);
}
