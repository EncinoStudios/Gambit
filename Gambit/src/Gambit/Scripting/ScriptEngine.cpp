#include "gbpch.h"

#include "Gambit/Scripting/ScriptEngine.h"

#include "Gambit/Asset/SceneAsset.h"
#include "Gambit/Audio/AudioWorld.h"
#include "Gambit/Core/VFS.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Input/InputSource.h"
#include "Gambit/Input/InputState.h"
#include "Gambit/Math/Random.h"
#include "Gambit/Physics/PhysicsWorld.h"
#include "Gambit/Platform/ScopedClassicLocale.h"
#include "Gambit/Reflection/TypeRegistry.h"
#include "Gambit/Renderer/DebugDraw.h"
#include "Gambit/Renderer/Systems/RenderExtractionSystem.h"
#include "Gambit/Scripting/Bindings/BindingSupport.h"
#include "Gambit/Scripting/Bindings/CoreBindings.h"
#include "Gambit/Scripting/Bindings/MissingMembers.h"
#include "Gambit/Scripting/LuaBindings.h"
#include "Gambit/Scripting/LuaLibrary.h"
#include "Gambit/Scripting/ScriptSystem.h"

#include <cctype>
#include <cstdarg>
#include <cstdlib>
#include <limits>
#include <set>
#include <utility>

namespace Gambit
{
	namespace Internal
	{
		struct ScriptEngineState
		{
			ScriptEngine* Owner = nullptr;
			ScriptEngineSpecification Specification;
			TypeRegistry* Types = nullptr;
			lua_State* Lua = nullptr;
			size_t MemoryUsed = 0;
			// The limits apply while a call from the engine runs (CallDepth > 0): what the engine itself does in the
			// state outside calls (binding the API, converting results) never fails for lack of memory.
			uint32_t CallDepth = 0;
			// While positive the memory limit does not apply (MemoryExemption).
			uint32_t MemoryExemptions = 0;
			// What the running call has done so far, in the units of ScriptLimits::InstructionsPerCall.
			uint64_t WorkDone = 0;
			// Whether the running call went over its budget at any point, even if the script caught the error.
			bool BudgetExceeded = false;
			// What every call of the state has done together.
			uint64_t TotalWork = 0;
			// While not 0, a call made at this depth is a call of its own with its own budget (ScopedIsolatedCalls).
			uint32_t IsolationDepth = 0;
			bool Frozen = false;
			Random OwnRandom;
			std::vector<ScriptError> Errors;
			std::vector<std::string> DataLoss;
			std::set<std::string, std::less<>> DataLossSources;
			std::string Warning; // the pieces of a warning so far
			Bindings::ScriptDeclarations Declarations;
			InputState Input;
			InputSource* Source = nullptr;
			DebugDrawList DebugShapes;
			Ref<const SceneAsset> PendingScene;
			std::string PendingScenePath;
			std::vector<std::string> LoadedScenes;
		};
	}

	namespace
	{
		using Internal::ScriptEngineState;

		// The watchdog runs every HookInterval instructions; once a call is over its budget, every instruction, so that
		// a script that catches the error with pcall cannot keep running.
		constexpr int HookInterval = 1000;

		// Work that is not VM instructions, in bytes per unit: filling (and later collecting) a block of memory, and
		// the full collection of everything in use that Lua runs when a block is refused.
		constexpr size_t AllocatedBytesPerUnit = 64;
		constexpr size_t CollectedBytesPerUnit = 64;
		// Hashing, comparing or copying a string that the engine reads.
		constexpr size_t ReadBytesPerUnit = 64;

		// Longer error messages are cut (a script can make them as long as its memory lasts).
		constexpr size_t MaxErrorMessage = 8192;

		// Work that the VM notes without a state at hand, until the watchdog of the running call sees it.
		thread_local uint64_t s_UnattributedWork = 0;

		constexpr const char* LoadedKey = "Gambit.Loaded";       // module name -> value, or LoadingMarker
		constexpr const char* TracebackKey = "Gambit.Traceback"; // of the latest error
		constexpr const char* FreezeKey = "Gambit.Freeze";       // the function that freezes the globals
		constexpr const char* GlobalsKey = "Gambit.Globals";     // the table of globals that scripts see
		constexpr const char* LoadingMarker = "Gambit.Loading";  // a light userdata: the module is being loaded

		// The chunk names of the engine's Lua library: "@Gambit/Lua/StateMachine.lua".
		constexpr std::string_view LibraryChunkPrefix = "@Gambit/Lua/";

		ScriptEngineState& GetState(lua_State* lua) noexcept
		{
			return **static_cast<ScriptEngineState**>(lua_getextraspace(lua));
		}

		// Suspends the memory limit where Lua must not fail: in the noexcept functions of sol2 (LuaUser.h) and while an
		// error is described. What is allocated then is small and still counted.
		class MemoryExemption
		{
		public:
			explicit MemoryExemption(ScriptEngineState& state) noexcept
				: m_State(state)
			{
				++m_State.MemoryExemptions;
			}
			~MemoryExemption() { --m_State.MemoryExemptions; }
			MemoryExemption(const MemoryExemption&) = delete;
			MemoryExemption& operator=(const MemoryExemption&) = delete;

		private:
			ScriptEngineState& m_State;
		};

		// Adds to the work of the running call, if any, and tells whether it is within its budget.
		bool AddWork(ScriptEngineState& state, uint64_t units) noexcept
		{
			if (state.CallDepth == 0)
			{
				return true;
			}
			constexpr uint64_t Maximum = std::numeric_limits<uint64_t>::max();
			units += std::min(std::exchange(s_UnattributedWork, 0), Maximum - units);
			state.WorkDone += std::min(units, Maximum - state.WorkDone);
			state.TotalWork += std::min(units, Maximum - state.TotalWork);
			const bool within = state.WorkDone <= state.Specification.Limits.InstructionsPerCall;
			state.BudgetExceeded = state.BudgetExceeded || !within;
			return within;
		}

		// The work of a call that AbortRunningCall ended.
		constexpr uint64_t AbortedWork = std::numeric_limits<uint64_t>::max();

		std::string WorkLimitMessage(const ScriptEngineState& state)
		{
			if (state.WorkDone == AbortedWork)
			{
				return Bindings::AbortedCallMessage;
			}
			return std::format(
				"instruction limit of {} exceeded (an endless loop?)", state.Specification.Limits.InstructionsPerCall);
		}

		void* Allocate(void* userData, void* pointer, size_t oldSize, size_t newSize) noexcept
		{
			ScriptEngineState& state = *static_cast<ScriptEngineState*>(userData);
			// Lua passes the kind of object instead of a size when it allocates a new block.
			const size_t previous = pointer != nullptr ? oldSize : 0;
			if (newSize == 0)
			{
				std::free(pointer);
				state.MemoryUsed -= previous;
				return nullptr;
			}
			if (newSize > previous && state.CallDepth > 0)
			{
				AddWork(state, 1 + newSize / AllocatedBytesPerUnit);
				if (state.MemoryExemptions == 0
				    && state.MemoryUsed - previous + newSize > state.Specification.Limits.MemoryBytes)
				{
					return nullptr; // Lua collects garbage and tries again, then raises a memory error
				}
			}
			void* block = std::realloc(pointer, newSize);
			if (block != nullptr)
			{
				state.MemoryUsed = state.MemoryUsed - previous + newSize;
			}
			return block;
		}

		// Prefixes the string on top of the stack with the location of the innermost running script function.
		void AddRunningLocation(lua_State* lua, int level)
		{
			lua_Debug frame;
			for (; lua_getstack(lua, level, &frame) != 0; ++level)
			{
				lua_getinfo(lua, "Sl", &frame);
				if (frame.currentline > 0)
				{
					lua_pushfstring(lua, "%s:%d: ", frame.short_src, frame.currentline);
					lua_insert(lua, -2);
					lua_concat(lua, 2);
					return;
				}
			}
		}

		void WatchdogHook(lua_State* lua, lua_Debug*);

		// From now on the hook runs, and raises the error again, at every instruction of `lua`.
		void TightenWatchdog(lua_State* lua) noexcept
		{
			lua_sethook(lua, &WatchdogHook, LUA_MASKCOUNT, 1);
		}

		// Does not return: lua_error throws (D-091).
		int RaiseWorkLimit(ScriptEngineState& state, lua_State* lua)
		{
			TightenWatchdog(lua);
			{
				const MemoryExemption exemption(state);
				const std::string message = WorkLimitMessage(state);
				lua_pushlstring(lua, message.data(), message.size());
				AddRunningLocation(lua, 0); // where the loop is
			}
			return lua_error(lua);
		}

		void WatchdogHook(lua_State* lua, lua_Debug*)
		{
			ScriptEngineState& state = GetState(lua);
			const int interval = lua_gethookcount(lua);
			if (!AddWork(state, static_cast<uint64_t>(interval)))
			{
				RaiseWorkLimit(state, lua);
			}
			if (interval != HookInterval)
			{
				// A coroutine that was running when an earlier call spent its budget.
				lua_sethook(lua, &WatchdogHook, LUA_MASKCOUNT, HookInterval);
			}
		}

		int Panic(lua_State* lua)
		{
			const char* message = lua_tostring(lua, -1);
			GB_CORE_CRITICAL(
				"unprotected Lua error (an engine bug): {}", message != nullptr ? message : "(no message)");
			return 0; // Lua aborts
		}

		void Warn(void* userData, const char* message, int toContinue)
		{
			ScriptEngineState& state = *static_cast<ScriptEngineState*>(userData);
			if (state.Warning.empty() && toContinue == 0 && message[0] == '@')
			{
				return; // a control message ("@on", "@off"): warnings are always on
			}
			state.Warning += message;
			if (toContinue == 0)
			{
				GB_WARN("[Lua] {}", state.Warning);
				state.Warning.clear();
			}
		}

		// sol2 calls this where Lua called into C++ and a binding threw: the message gets the location of the calling
		// script line, as a Lua error would.
		int HandleBindingException(lua_State* lua, sol::optional<const std::exception&>, sol::string_view what)
		{
			PushCallerLocation(lua);
			lua_pushlstring(lua, what.data(), what.size());
			lua_concat(lua, 2);
			return 1;
		}

		// Whether the first line of `text` starts with a location "<chunk>:<line>:".
		bool HasLocation(std::string_view text) noexcept
		{
			const std::string_view line = text.substr(0, text.find('\n'));
			for (size_t colon = line.find(':'); colon != std::string_view::npos; colon = line.find(':', colon + 1))
			{
				size_t end = colon + 1;
				while (end < line.size() && std::isdigit(static_cast<unsigned char>(line[end])) != 0)
				{
					++end;
				}
				if (end > colon + 1 && end < line.size() && line[end] == ':')
				{
					return true;
				}
			}
			return false;
		}

		// The message handler of every call: makes the error a string that starts with its location (errors raised
		// without one get the location of the innermost script function) and keeps the traceback in the registry.
		int MessageHandler(lua_State* lua)
		{
			if (lua_type(lua, 1) != LUA_TSTRING)
			{
				if (luaL_callmeta(lua, 1, "__tostring") == 0 || lua_type(lua, -1) != LUA_TSTRING)
				{
					lua_pushfstring(lua, "(an error object of type %s)", luaL_typename(lua, 1));
				}
				lua_replace(lua, 1);
				lua_settop(lua, 1);
			}
			const MemoryExemption exemption(GetState(lua));
			size_t size = 0;
			const char* text = lua_tolstring(lua, 1, &size);
			if (size > MaxErrorMessage)
			{
				lua_pushlstring(lua, text, MaxErrorMessage);
				lua_pushfstring(lua, "... (%I bytes)", static_cast<lua_Integer>(size));
				lua_concat(lua, 2);
				lua_replace(lua, 1);
				text = lua_tolstring(lua, 1, &size);
			}
			if (!HasLocation(std::string_view(text, size)))
			{
				AddRunningLocation(lua, 1);
			}
			luaL_traceback(lua, lua, nullptr, 1);
			lua_setfield(lua, LUA_REGISTRYINDEX, TracebackKey);
			lua_settop(lua, 1);
			return 1;
		}

		// "Scripts/Spin.lua:12: message" -> file and line.
		void ParseLocation(ScriptError& error)
		{
			const std::string_view text = error.Message;
			const std::string_view line = text.substr(0, text.find('\n'));
			for (size_t colon = line.find(':'); colon != std::string_view::npos; colon = line.find(':', colon + 1))
			{
				size_t end = colon + 1;
				int32_t number = 0;
				while (end < line.size() && std::isdigit(static_cast<unsigned char>(line[end])) != 0
				       && number < 100'000'000)
				{
					number = number * 10 + (line[end] - '0');
					++end;
				}
				if (end > colon + 1 && end < line.size() && line[end] == ':')
				{
					error.File = std::string(line.substr(0, colon));
					error.Line = number;
					return;
				}
			}
		}

		std::string ToStdString(lua_State* lua, int index)
		{
			size_t size = 0;
			const char* text = lua_tolstring(lua, index, &size);
			return text != nullptr ? std::string(text, size) : std::string();
		}

		void BeginCall(ScriptEngineState& state)
		{
			if (state.CallDepth++ == 0)
			{
				state.WorkDone = 0;
				state.BudgetExceeded = false;
				s_UnattributedWork = 0;
				lua_sethook(state.Lua, &WatchdogHook, LUA_MASKCOUNT, HookInterval);
			}
		}

		void EndCall(ScriptEngineState& state)
		{
			--state.CallDepth;
		}

		// lua_pcall on `lua` (the main thread or the coroutine that is running) with the message handler and, when
		// `limited`, the limits (engine code runs without them); on failure nothing is left on the stack of the
		// function and its arguments, and the error is returned.
		Result<void> ProtectedCall(
			ScriptEngineState& state, lua_State* lua, int argumentCount, int resultCount, std::string_view context,
			bool record, bool limited = true)
		{
			const int functionIndex = lua_gettop(lua) - argumentCount;
			GB_CORE_ASSERT(functionIndex >= 1, "ProtectedCall needs a function below its arguments");
			// The message handler, the traceback and the results need room on the stack (Lua checks the room for the
			// call itself).
			if (lua_checkstack(lua, 4 + std::max(resultCount, 0)) == 0)
			{
				lua_settop(lua, functionIndex - 1);
				ScriptError error;
				error.Message = "the Lua stack is full";
				error.Context = std::string(context);
				Error result = Error::Format("{}: {}", context, error.Message);
				if (record)
				{
					state.Owner->ReportError(std::move(error));
				}
				return result;
			}
			lua_pushcfunction(lua, &MessageHandler);
			lua_insert(lua, functionIndex);
			lua_pushnil(lua);
			lua_setfield(lua, LUA_REGISTRYINDEX, TracebackKey);

			const bool isolated = limited && state.IsolationDepth != 0 && state.CallDepth == state.IsolationDepth;
			uint64_t outerWork = 0;
			bool outerExceeded = false;
			if (limited)
			{
				if (isolated)
				{
					AddWork(state, 0); // what the outer call did is its own
					outerWork = std::exchange(state.WorkDone, 0);
					outerExceeded = std::exchange(state.BudgetExceeded, false);
				}
				BeginCall(state);
			}
			const int status = [&] {
				const ScopedClassicLocale locale; // Lua formats, parses and classifies with the C library
				return lua_pcall(lua, argumentCount, resultCount, functionIndex);
			}();
			if (limited)
			{
				EndCall(state);
				if (isolated)
				{
					state.WorkDone = outerWork;
					state.BudgetExceeded = outerExceeded;
				}
			}
			lua_remove(lua, functionIndex);
			if (status == LUA_OK)
			{
				return {};
			}

			ScriptError error;
			if (status == LUA_ERRMEM)
			{
				error.Message = std::format(
					"the script ran out of memory: the limit is {} bytes ({} in use)",
					state.Specification.Limits.MemoryBytes, state.MemoryUsed);
			}
			else
			{
				error.Message = ToStdString(lua, -1);
			}
			lua_pop(lua, 1);
			lua_getfield(lua, LUA_REGISTRYINDEX, TracebackKey);
			error.Traceback = ToStdString(lua, -1);
			lua_pop(lua, 1);
			ParseLocation(error);
			error.Context = std::string(context);
			if (state.Specification.Scene != nullptr)
			{
				error.Tick = state.Specification.Scene->GetTick();
			}
			Error result(std::format("{}: {}", context, error.Message));
			if (record)
			{
				state.Owner->ReportError(std::move(error));
			}
			return result;
		}

		bool IsIdentifier(std::string_view text) noexcept
		{
			const auto isLetter = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; };
			return !text.empty() && isLetter(text.front())
				&& std::ranges::all_of(text, [&](char c) { return isLetter(c) || (c >= '0' && c <= '9'); });
		}

		// "Util.Math": identifiers separated by dots.
		bool IsModuleName(std::string_view name) noexcept
		{
			if (name.empty())
			{
				return false;
			}
			for (size_t start = 0;;)
			{
				const size_t dot = name.find('.', start);
				if (!IsIdentifier(
						name.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start)))
				{
					return false;
				}
				if (dot == std::string_view::npos)
				{
					return true;
				}
				start = dot + 1;
			}
		}

		// The module a script file is, when it has a valid name below the scripts directory: "Scripts/Util/Math.lua"
		// is "Util.Math".
		std::optional<std::string> ModuleOfPath(std::string_view scriptsDirectory, std::string_view path)
		{
			const std::string prefix = std::string(scriptsDirectory) + "/";
			if (!path.starts_with(prefix) || !path.ends_with(".lua"))
			{
				return std::nullopt;
			}
			std::string module(path.substr(prefix.size(), path.size() - prefix.size() - 4));
			std::ranges::replace(module, '/', '.');
			if (module.starts_with("Gambit.") || !IsModuleName(module))
			{
				return std::nullopt;
			}
			return module;
		}

		const EmbeddedTextFile* FindLibraryModule(std::string_view name)
		{
			const std::span<const EmbeddedTextFile> library = GetEngineLuaLibrary();
			const auto found = std::ranges::lower_bound(library, name, {}, &EmbeddedTextFile::Name);
			return found != library.end() && found->Name == name ? &*found : nullptr;
		}

		// Pushes Loaded[module] (nil when absent).
		void PushLoaded(lua_State* lua, std::string_view module)
		{
			lua_getfield(lua, LUA_REGISTRYINDEX, LoadedKey);
			lua_pushlstring(lua, module.data(), module.size());
			lua_rawget(lua, -2);
			lua_remove(lua, -2);
		}

		// Loaded[module] = the value on top of the stack (popped).
		void SetLoaded(lua_State* lua, std::string_view module)
		{
			lua_getfield(lua, LUA_REGISTRYINDEX, LoadedKey);
			lua_pushlstring(lua, module.data(), module.size());
			lua_pushvalue(lua, -3);
			lua_rawset(lua, -3);
			lua_pop(lua, 2);
		}

		void MarkLoading(lua_State* lua, std::string_view module)
		{
			lua_pushlightuserdata(lua, const_cast<char*>(LoadingMarker));
			SetLoaded(lua, module);
		}

		bool IsLoadingMarker(lua_State* lua, int index)
		{
			return lua_type(lua, index) == LUA_TLIGHTUSERDATA && lua_touserdata(lua, index) == LoadingMarker;
		}

		// Compiles a text chunk and leaves the function, or the error message, on the stack. Its globals are those that
		// scripts see; the chunks of the engine, which load before that table exists, keep Lua's own.
		int LoadChunk(lua_State* lua, std::string_view text, const char* chunkName)
		{
			const int status = luaL_loadbufferx(lua, text.data(), text.size(), chunkName, "t");
			if (status == LUA_OK && lua_getfield(lua, LUA_REGISTRYINDEX, GlobalsKey) != LUA_TTABLE)
			{
				lua_pop(lua, 1);
			}
			else if (status == LUA_OK && lua_setupvalue(lua, -2, 1) == nullptr)
			{
				lua_pop(lua, 1); // the chunk uses no globals
			}
			return status;
		}

		// The sandbox's `load`: text chunks only; an environment table may replace the globals of the chunk. Like
		// Lua's load it returns nil and a message when the chunk does not compile.
		int SandboxLoad(lua_State* lua)
		{
			if (lua_type(lua, 1) != LUA_TSTRING)
			{
				return luaL_error(lua, "load: the chunk must be a string (scripts load text only)");
			}
			size_t size = 0;
			const char* text = lua_tolstring(lua, 1, &size);
			gb_lua_count_work(lua, size); // compiling runs in C
			const char* chunkName = luaL_optstring(lua, 2, "=(load)");
			const char* mode = luaL_optstring(lua, 3, "t");
			const bool hasEnvironment = !lua_isnone(lua, 4);
			if (std::string_view(mode) != "t")
			{
				lua_pushnil(lua);
				lua_pushstring(lua, "binary chunks are not allowed: load accepts text only (mode \"t\")");
				return 2;
			}
			if (LoadChunk(lua, std::string_view(text, size), chunkName) != LUA_OK)
			{
				lua_pushnil(lua);
				lua_insert(lua, -2);
				return 2;
			}
			if (hasEnvironment)
			{
				lua_pushvalue(lua, 4);
				if (lua_setupvalue(lua, -2, 1) == nullptr)
				{
					lua_pop(lua, 1);
				}
			}
			return 1;
		}

		// The sandbox's `setmetatable`: refuses finalizers and weak tables, whose behavior depends on when the garbage
		// collector runs (D-011). The original function is upvalue 1.
		int SandboxSetMetatable(lua_State* lua)
		{
			if (lua_type(lua, 2) == LUA_TTABLE)
			{
				for (const char* field : { "__gc", "__mode" })
				{
					lua_pushstring(lua, field);
					const bool present = lua_rawget(lua, 2) != LUA_TNIL;
					lua_pop(lua, 1);
					if (present)
					{
						return luaL_error(
							lua,
							"setmetatable: metatables with %s are not allowed: finalizers and weak tables make "
							"scripts depend on the garbage collector",
							field);
					}
				}
			}
			lua_pushvalue(lua, lua_upvalueindex(1));
			lua_insert(lua, 1);
			lua_call(lua, lua_gettop(lua) - 1, 1);
			return 1;
		}

		// The sandbox's `getmetatable`: false for the engine's userdata, whose metatables hold what sol2 needs to use
		// and destroy them safely. The original function is upvalue 1.
		int SandboxGetMetatable(lua_State* lua)
		{
			luaL_checkany(lua, 1);
			if (lua_type(lua, 1) == LUA_TUSERDATA)
			{
				lua_pushboolean(lua, 0);
				return 1;
			}
			lua_settop(lua, 1);
			lua_pushvalue(lua, lua_upvalueindex(1));
			lua_insert(lua, 1);
			lua_call(lua, 1, 1);
			return 1;
		}

		// The __gc of the engine's userdata. sol2 finds metamethods as members too, so a script can call this one
		// (`value:__gc()`): what is destroyed gets a metatable that no function accepts and that does nothing when the
		// collector comes. Upvalues: the metatable this belongs to, sol2's destructor, the metatable of the destroyed.
		int DestroyUserdata(lua_State* lua)
		{
			if (lua_type(lua, 1) != LUA_TUSERDATA || lua_getmetatable(lua, 1) == 0
			    || lua_rawequal(lua, -1, lua_upvalueindex(1)) == 0)
			{
				return 0;
			}
			lua_settop(lua, 1);
			lua_tocfunction(lua, lua_upvalueindex(2))(lua);
			lua_settop(lua, 1);
			lua_pushvalue(lua, lua_upvalueindex(3));
			lua_setmetatable(lua, 1);
			return 0;
		}

		// The __newindex of the engine's types (`Vec3.Dot = f`).
		int RefuseTypeChange(lua_State* lua)
		{
			lua_pushliteral(lua, "the engine's types cannot be changed");
			AddRunningLocation(lua, 1);
			return lua_error(lua);
		}

		// Makes the metatables that sol2 made for the bound types safe against scripts: sol2 trusts its callers with
		// them. They are in the registry under "sol.<type>...", and so are the tables that scripts know as Vec3,
		// Entity,
		// ..., whose own metatable adds members to the type.
		void SealTypes(lua_State* lua)
		{
			lua_createtable(lua, 0, 1);
			lua_pushliteral(lua, "destroyed");
			lua_setfield(lua, -2, "__name");
			const int destroyed = lua_gettop(lua);
			lua_pushnil(lua);
			while (lua_next(lua, LUA_REGISTRYINDEX) != 0)
			{
				if (lua_type(lua, -2) == LUA_TSTRING && std::string_view(lua_tostring(lua, -2)).starts_with("sol.")
				    && lua_istable(lua, -1))
				{
					const int metatable = lua_gettop(lua);
					lua_pushliteral(lua, "__gc");
					if (lua_rawget(lua, metatable) == LUA_TFUNCTION && lua_iscfunction(lua, -1) != 0)
					{
						const int destroy = lua_gettop(lua);
						lua_pushliteral(lua, "__gc");
						lua_pushvalue(lua, metatable);
						lua_pushvalue(lua, destroy);
						lua_pushvalue(lua, destroyed);
						lua_pushcclosure(lua, &DestroyUserdata, 3);
						lua_rawset(lua, metatable);
					}
					lua_settop(lua, metatable);
					if (lua_getmetatable(lua, metatable) != 0)
					{
						lua_pushliteral(lua, "__newindex");
						lua_pushcfunction(lua, &RefuseTypeChange);
						lua_rawset(lua, -3);
						lua_pushliteral(lua, "__metatable");
						lua_pushboolean(lua, 0);
						lua_rawset(lua, -3);
					}
					lua_settop(lua, metatable);
				}
				lua_pop(lua, 1);
			}
			lua_pop(lua, 1);
		}

		// Engine code run once in every state: makes the table of globals that scripts see, which lacks sol2's
		// internal values (a script that replaced one would free the types behind it), and returns it with the function
		// that freezes it (FinishLoading).
		constexpr std::string_view SandboxChunk = R"lua(
local engine, next, type, error, tostring, rawequal, rawset, rawget, setmetatable = ...

local G = {}
for key, value in next, engine do
	if type(key) ~= "string" or key:sub(1, 4) ~= "sol." then
		G[key] = value
	end
end
G._G = G
local metatable = { __metatable = false }
setmetatable(G, metatable)

return G, function()
	local backing = {}
	for key, value in next, G do
		backing[key] = value
	end
	for key in next, backing do
		rawset(G, key, nil)
	end
	local frozen = "globals are frozen once the scripts are loaded: keep state in components and helpers in locals"
	backing.rawset = function(t, key, value)
		if rawequal(t, G) then
			error("cannot assign the global '" .. tostring(key) .. "': " .. frozen, 2)
		end
		return rawset(t, key, value)
	end
	backing.rawget = function(t, key)
		if rawequal(t, G) then
			return rawget(backing, key)
		end
		return rawget(t, key)
	end
	metatable.__index = backing
	metatable.__newindex = function(_, key)
		error("cannot assign the global '" .. tostring(key) .. "': " .. frozen, 2)
	end
	metatable.__pairs = function()
		return function(_, key)
			return next(backing, key)
		end, G, nil
	end
end
)lua";

		// Opens the libraries of the sandbox; the binders add the engine's API to them.
		Result<void> OpenLibraries(ScriptEngineState& state)
		{
			lua_State* lua = state.Lua;
			if (lua_checkstack(lua, 16) == 0)
			{
				return Error("the Lua stack cannot grow");
			}
			const std::array<std::pair<const char*, lua_CFunction>, 6> libraries = { {
				{ LUA_GNAME, &luaopen_base },
				{ LUA_COLIBNAME, &luaopen_coroutine },
				{ LUA_TABLIBNAME, &luaopen_table },
				{ LUA_STRLIBNAME, &luaopen_string },
				{ LUA_MATHLIBNAME, &luaopen_math },
				{ LUA_UTF8LIBNAME, &luaopen_utf8 },
			} };
			for (const auto& [name, open] : libraries)
			{
				luaL_requiref(lua, name, open, 1);
				lua_pop(lua, 1);
			}

			lua_pushglobaltable(lua);
			for (const char* removed : { "dofile", "loadfile", "collectgarbage", "print" }) // the Debug binder logs
			{
				lua_pushnil(lua);
				lua_setfield(lua, -2, removed);
			}
			lua_pushcfunction(lua, &SandboxLoad);
			lua_setfield(lua, -2, "load");
			lua_getfield(lua, -1, "setmetatable");
			lua_pushcclosure(lua, &SandboxSetMetatable, 1);
			lua_setfield(lua, -2, "setmetatable");
			lua_getfield(lua, -1, "getmetatable");
			lua_pushcclosure(lua, &SandboxGetMetatable, 1);
			lua_setfield(lua, -2, "getmetatable");
			lua_getfield(lua, -1, LUA_STRLIBNAME);
			lua_pushnil(lua);
			lua_setfield(lua, -2, "dump"); // bytecode is useless where only text loads
			lua_pop(lua, 2);
			Bindings::OpenMathLibrary(lua);

			lua_newtable(lua);
			lua_setfield(lua, LUA_REGISTRYINDEX, LoadedKey);
			return {};
		}

		// Ends the setup of a state: what follows is for scripts.
		Result<void> CloseSandbox(ScriptEngineState& state)
		{
			lua_State* lua = state.Lua;
			SealTypes(lua);
			if (LoadChunk(lua, SandboxChunk, "=(sandbox)") != LUA_OK)
			{
				return Error::Format("the sandbox does not compile: {}", ToStdString(lua, -1));
			}
			lua_pushglobaltable(lua);
			for (const char* name : { "next", "type", "error", "tostring", "rawequal", "rawset", "rawget" })
			{
				lua_getglobal(lua, name);
			}
			lua_getglobal(lua, "setmetatable");
			if (Result<void> ran = ProtectedCall(state, lua, 9, 2, "creating the sandbox", false, false); !ran)
			{
				return ran;
			}
			lua_setfield(lua, LUA_REGISTRYINDEX, FreezeKey);
			lua_setfield(lua, LUA_REGISTRYINDEX, GlobalsKey); // LoadChunk uses it from now on
			return {};
		}

		// Runs a module's source on `lua` and leaves its value on the stack (true when it returns nothing). Errors
		// carry the location and are not recorded: the caller decides.
		Result<void> RunModule(
			ScriptEngineState& state, lua_State* lua, std::string_view chunkName, std::string_view source,
			std::string_view context, bool record)
		{
			if (LoadChunk(lua, source, std::string(chunkName).c_str()) != LUA_OK)
			{
				ScriptError error;
				error.Message = ToStdString(lua, -1);
				lua_pop(lua, 1);
				ParseLocation(error);
				error.Context = std::string(context);
				Error result(std::format("{}: {}", context, error.Message));
				if (record)
				{
					state.Owner->ReportError(std::move(error));
				}
				return result;
			}
			if (Result<void> ran = ProtectedCall(state, lua, 0, 1, context, record); !ran)
			{
				return ran;
			}
			if (lua_isnil(lua, -1))
			{
				lua_pop(lua, 1);
				lua_pushboolean(lua, 1);
			}
			return {};
		}

		// `require(name)`: a module of the project ("Util.Math" is <Scripts>/Util/Math.lua) or of the engine library
		// ("Gambit.StateMachine"), run once and cached.
		sol::object Require(sol::this_state lua, std::string_view name)
		{
			ScriptEngineState& state = GetState(lua);
			CountScriptWork(*state.Owner, name.size());
			if (!IsModuleName(name))
			{
				ThrowScriptError(
					"require: '{}' is not a module name (identifiers separated by dots: \"Util.Math\")", name);
			}
			PushLoaded(lua, name);
			if (IsLoadingMarker(lua, -1))
			{
				lua_pop(lua, 1);
				ThrowScriptError("require: module '{}' requires itself (a cycle of requires)", name);
			}
			if (!lua_isnil(lua, -1))
			{
				return sol::stack::pop<sol::object>(lua);
			}
			lua_pop(lua, 1);

			std::string chunkName;
			std::string source;
			if (name.starts_with("Gambit."))
			{
				const EmbeddedTextFile* module = FindLibraryModule(name);
				if (module == nullptr)
				{
					ThrowScriptError("require: the engine library has no module '{}'", name);
				}
				chunkName = std::format("{}{}.lua", LibraryChunkPrefix, name.substr(7));
				std::ranges::replace(chunkName.begin() + LibraryChunkPrefix.size(), chunkName.end() - 4, '.', '/');
				source = std::string(module->Text);
			}
			else
			{
				std::string path = std::string(name);
				std::ranges::replace(path, '.', '/');
				path = std::format("{}/{}.lua", state.Specification.ScriptsDirectory, path);
				const VFS* files = state.Specification.Files;
				Result<std::string> text = files != nullptr
					? files->ReadText(path)
					: Result<std::string>(Error("the engine has no project files"));
				if (!text)
				{
					ThrowScriptError("require: module '{}' not found ({}: {})", name, path, text.GetError().Message);
				}
				chunkName = "@" + path;
				source = std::move(*text);
			}

			MarkLoading(lua, name);
			if (Result<void> ran =
			        RunModule(state, lua, chunkName, source, std::format("loading module '{}'", name), false);
			    !ran)
			{
				lua_pushnil(lua);
				SetLoaded(lua, name);
				ThrowScriptError("{}", ran.GetError().Message);
			}
			lua_pushvalue(lua, -1);
			SetLoaded(lua, name);
			return sol::stack::pop<sol::object>(lua);
		}
	}

	namespace
	{
		// Fail(message): raises an error at the script line that called the library, however many of the library's
		// functions are between them.
		int FailForLibrary(lua_State* lua)
		{
			luaL_checkstring(lua, 1);
			lua_settop(lua, 1);
			PushCallerLocation(lua);
			lua_insert(lua, 1);
			lua_concat(lua, 2);
			return lua_error(lua);
		}

		// MissingMember(type): the `__index` that raises an error for a member that the documented type does not have.
		int MissingMemberForLibrary(lua_State* lua)
		{
			Bindings::PushMissingMemberIndex(lua, *GetState(lua).Specification.Api, luaL_checkstring(lua, 1));
			return 1;
		}

		// IsComponent(value): whether it is a component or a struct of an entity, which has fields.
		int IsComponentForLibrary(lua_State* lua)
		{
			const std::string type = GetLuaTypeName(lua, 1);
			lua_pushboolean(lua, type == "a ComponentProxy" || type == "a StructProxy");
			return 1;
		}

		constexpr std::string_view LibrarySupportModule = "Gambit.Support";

		// Pushes what the engine's Lua library uses of the engine.
		void PushLibrarySupport(ScriptEngineState& state)
		{
			lua_createtable(state.Lua, 0, 3);
			lua_pushcfunction(state.Lua, &IsComponentForLibrary);
			lua_setfield(state.Lua, -2, "IsComponent");
			lua_pushcfunction(state.Lua, &FailForLibrary);
			lua_setfield(state.Lua, -2, "Fail");
			lua_pushcfunction(state.Lua, &MissingMemberForLibrary);
			lua_setfield(state.Lua, -2, "MissingMember");
		}
	}

	// ---- ScriptEngine ----

	void CountScriptWork(ScriptEngine& engine, uint64_t units)
	{
		ScriptEngineState& state = GetState(engine.GetLuaState());
		if (!AddWork(state, units))
		{
			throw ScriptException(WorkLimitMessage(state)); // raising it tightens the watchdog (gb_lua_note_work)
		}
	}

	Bindings::ScopedIsolatedCalls::ScopedIsolatedCalls(ScriptEngine& engine) noexcept
		: m_Engine(engine)
	{
		ScriptEngineState& state = GetState(engine.GetLuaState());
		m_Previous = std::exchange(state.IsolationDepth, state.CallDepth);
	}

	Bindings::ScopedIsolatedCalls::~ScopedIsolatedCalls()
	{
		GetState(m_Engine.GetLuaState()).IsolationDepth = m_Previous;
	}

	void Bindings::AbortRunningCall(ScriptEngine& engine, lua_State* thread) noexcept
	{
		ScriptEngineState& state = GetState(engine.GetLuaState());
		if (!state.BudgetExceeded) // else the watchdog goes on as it began
		{
			state.WorkDone = AbortedWork;
			state.BudgetExceeded = true;
		}
		TightenWatchdog(state.Lua);
		TightenWatchdog(thread);
	}

	bool Bindings::IsCallBudgetExceeded(const ScriptEngine& engine) noexcept
	{
		return GetState(engine.GetLuaState()).BudgetExceeded;
	}

	uint64_t Bindings::GetTotalScriptWork(const ScriptEngine& engine) noexcept
	{
		return GetState(engine.GetLuaState()).TotalWork;
	}

	ScriptEngine& GetScriptEngine(lua_State* state) noexcept
	{
		return *GetState(state).Owner;
	}

	ScriptLocation GetCallerLocation(lua_State* state)
	{
		lua_Debug frame;
		for (int level = 1; lua_getstack(state, level, &frame) != 0; ++level)
		{
			lua_getinfo(state, "Sl", &frame);
			if (frame.currentline > 0)
			{
				return ScriptLocation{ frame.short_src, frame.currentline };
			}
		}
		return {};
	}

	void PushCallerLocation(lua_State* state)
	{
		lua_Debug frame;
		for (int level = 1; lua_getstack(state, level, &frame) != 0; ++level)
		{
			lua_getinfo(state, "Sl", &frame);
			if (frame.currentline > 0 && !std::string_view(frame.source).starts_with(LibraryChunkPrefix))
			{
				lua_pushfstring(state, "%s:%d: ", frame.short_src, frame.currentline);
				return;
			}
		}
		lua_pushliteral(state, "");
	}

	Bindings::ScriptDeclarations& Bindings::GetDeclarations(ScriptEngine& engine)
	{
		return GetState(engine.GetLuaState()).Declarations;
	}

	Result<void>
	CallScriptFunction(ScriptEngine& engine, int argumentCount, int resultCount, std::string_view context, bool record)
	{
		return ProtectedCall(
			GetState(engine.GetLuaState()), engine.GetLuaState(), argumentCount, resultCount, context, record);
	}

	void ScriptEngine::RegisterBinder(std::string_view name, ScriptBinderFunction bind)
	{
		ApiRegistry::Get().RegisterBinder(name, std::move(bind));
	}

	ScriptEngine::ScriptEngine(ConstructionKey, ScriptEngineSpecification specification)
		: m_State(CreateScope<Internal::ScriptEngineState>())
	{
		m_State->Owner = this;
		m_State->Specification = std::move(specification);
		ScriptEngineSpecification& spec = m_State->Specification;
		m_State->Types = spec.Types != nullptr ? spec.Types
			: spec.Scene != nullptr            ? &spec.Scene->GetTypeRegistry()
											   : &TypeRegistry::Get();
		if (spec.Api == nullptr)
		{
			spec.Api = &ApiRegistry::Get();
		}
		m_State->Input.SetActions(spec.Actions);
	}

	ScriptEngine::~ScriptEngine()
	{
		if (m_State->Lua != nullptr)
		{
			m_State->Declarations = {}; // its references into the state go first
			lua_close(m_State->Lua);
		}
	}

	Result<Ref<ScriptEngine>> ScriptEngine::Create(ScriptEngineSpecification specification)
	{
		if (specification.Mode == ScriptMode::Simulation && specification.Scene == nullptr)
		{
			return Error("a simulation script engine needs a world");
		}
		if (specification.Mode == ScriptMode::Schema && specification.Scene != nullptr)
		{
			return Error("a schema script engine has no world");
		}
		if (specification.Limits.MemoryBytes == 0 || specification.Limits.InstructionsPerCall == 0)
		{
			return Error("the script limits must not be zero");
		}
		if (specification.ScriptsDirectory.empty())
		{
			return Error("the scripts directory must not be empty");
		}

		Ref<ScriptEngine> engine = CreateRef<ScriptEngine>(ConstructionKey{}, std::move(specification));
		ScriptEngineState& state = *engine->m_State;
		state.Lua = lua_newstate(&Allocate, &state);
		if (state.Lua == nullptr)
		{
			return Error("cannot create a Lua state: out of memory");
		}
		*static_cast<ScriptEngineState**>(lua_getextraspace(state.Lua)) = &state;
		sol::set_default_state(state.Lua, &Panic);
		sol::set_default_exception_handler(state.Lua, &HandleBindingException);
		lua_setwarnf(state.Lua, &Warn, &state);
		lua_sethook(state.Lua, &WatchdogHook, LUA_MASKCOUNT, HookInterval);

		if (Result<void> opened = OpenLibraries(state); !opened)
		{
			return opened.GetError();
		}
		sol::state_view(state.Lua).set_function("require", &Require);

		ScriptBindingContext context(*engine);
		for (const ScriptBinder& binder : state.Specification.Api->GetBinders())
		{
			try
			{
				binder.Bind(context);
			}
			catch (const std::exception& exception)
			{
				return Error::Format("the script binder '{}' failed: {}", binder.Name, exception.what());
			}
		}
		try
		{
			context.Finish(*state.Specification.Api);
		}
		catch (const std::exception& exception)
		{
			return Error::Format("finishing the script API failed: {}", exception.what());
		}

		// The engine library modules become globals named by their last part, but the one that the others use: it is
		// loaded here too, first by its name, so that a failure to load it is not reported as one of theirs. What they
		// need of the engine is a module that is gone when scripts load.
		PushLibrarySupport(state);
		SetLoaded(state.Lua, LibrarySupportModule);
		for (const EmbeddedTextFile& module : GetEngineLuaLibrary())
		{
			lua_State* lua = state.Lua;
			lua_getglobal(lua, "require");
			lua_pushlstring(lua, module.Name.data(), module.Name.size());
			if (Result<void> loaded =
			        ProtectedCall(state, lua, 1, 1, std::format("loading {}", module.Name), false, false);
			    !loaded)
			{
				return loaded.GetError();
			}
			const std::string_view global = module.Name.substr(module.Name.find_last_of('.') + 1);
			if (global == "Arguments")
			{
				lua_pop(lua, 1);
				continue;
			}
			lua_setglobal(lua, std::string(global).c_str());
		}
		lua_pushnil(state.Lua);
		SetLoaded(state.Lua, LibrarySupportModule);
		context.GuardTables(*state.Specification.Api);
		if (Result<void> closed = CloseSandbox(state); !closed)
		{
			return closed.GetError();
		}
		return engine;
	}

	// ---- Loading ----

	Result<void> ScriptEngine::LoadScripts()
	{
		return LoadScripts(m_State->Specification.ScriptsDirectory);
	}

	Result<void> ScriptEngine::LoadScripts(std::string_view directory)
	{
		ScriptEngineState& state = *m_State;
		const VFS* files = state.Specification.Files;
		if (files == nullptr || !files->Exists(directory))
		{
			return {};
		}
		Result<std::vector<DirectoryEntry>> entries = files->List(directory, true);
		if (!entries)
		{
			return Error::Format("cannot list the scripts in '{}': {}", directory, entries.GetError().Message);
		}

		size_t failures = 0;
		size_t scripts = 0;
		std::optional<Error> first;
		for (const DirectoryEntry& entry : *entries)
		{
			if (entry.IsDirectory || !entry.Path.ends_with(".lua"))
			{
				continue;
			}
			++scripts;
			if (const std::optional<std::string> module =
			        ModuleOfPath(state.Specification.ScriptsDirectory, entry.Path);
			    module.has_value())
			{
				PushLoaded(state.Lua, *module);
				const bool loaded = !lua_isnil(state.Lua, -1);
				lua_pop(state.Lua, 1);
				if (loaded)
				{
					continue; // a script required it already
				}
			}
			Result<void> result = [&]() -> Result<void> {
				Result<std::string> source = files->ReadText(entry.Path);
				if (!source)
				{
					ScriptError error;
					error.Message = std::format("cannot read the script: {}", source.GetError().Message);
					error.File = entry.Path;
					error.Context = std::format("loading {}", entry.Path);
					ReportError(error);
					return Error::Format("{}: {}", entry.Path, error.Message);
				}
				return LoadScript(entry.Path, *source);
			}();
			if (!result)
			{
				++failures;
				if (!first.has_value())
				{
					first = result.GetError();
				}
			}
		}
		if (failures > 0)
		{
			return Error::Format(
				"{} of {} scripts failed to load{}", failures, scripts,
				first.has_value() ? std::format(" (the first: {})", first->Message) : std::string());
		}
		return {};
	}

	Result<void> ScriptEngine::LoadScript(std::string_view path, std::string_view source)
	{
		ScriptEngineState& state = *m_State;
		if (state.Frozen)
		{
			return Error::Format("cannot load '{}': loading is finished", path);
		}
		const std::optional<std::string> module = ModuleOfPath(state.Specification.ScriptsDirectory, path);
		if (module.has_value())
		{
			MarkLoading(state.Lua, *module);
		}
		Result<void> ran =
			RunModule(state, state.Lua, "@" + std::string(path), source, std::format("loading {}", path), true);
		if (!ran)
		{
			if (module.has_value())
			{
				lua_pushnil(state.Lua);
				SetLoaded(state.Lua, *module);
			}
			return ran;
		}
		if (module.has_value())
		{
			SetLoaded(state.Lua, *module);
		}
		else
		{
			lua_pop(state.Lua, 1);
		}
		return {};
	}

	void ScriptEngine::FinishLoading()
	{
		ScriptEngineState& state = *m_State;
		if (state.Frozen)
		{
			return;
		}
		lua_getfield(state.Lua, LUA_REGISTRYINDEX, FreezeKey);
		[[maybe_unused]] const Result<void> frozen =
			ProtectedCall(state, state.Lua, 0, 0, "freezing the globals", false, false);
		GB_CORE_ASSERT(frozen.HasValue(), "freezing the globals failed: {}", frozen ? "" : frozen.GetError().Message);
		state.Frozen = true;
	}

	bool ScriptEngine::IsLoadingFinished() const noexcept
	{
		return m_State->Frozen;
	}

	Result<ScriptValue> ScriptEngine::Evaluate(std::string_view code, std::string_view chunkName)
	{
		ScriptEngineState& state = *m_State;
		lua_State* lua = state.Lua;
		if (LoadChunk(lua, code, std::string(chunkName).c_str()) != LUA_OK)
		{
			std::string message = ToStdString(lua, -1);
			lua_pop(lua, 1);
			return Error(std::move(message));
		}
		lua_getfield(lua, LUA_REGISTRYINDEX, Bindings::WorldObjectKey);
		const int argumentCount = lua_isnil(lua, -1) ? 0 : 1;
		if (argumentCount == 0)
		{
			lua_pop(lua, 1);
		}
		if (Result<void> ran = ProtectedCall(state, lua, argumentCount, 1, "evaluate", false); !ran)
		{
			return ran.GetError();
		}
		Result<ScriptValue> value = Bindings::ReadScriptValue(lua, -1);
		lua_pop(lua, 1);
		return value;
	}

	std::span<const ScriptComponentDeclaration> ScriptEngine::GetComponents() const noexcept
	{
		return m_State->Declarations.Components;
	}

	std::span<const ScriptSystemDeclaration> ScriptEngine::GetSystems() const noexcept
	{
		return m_State->Declarations.Systems;
	}

	std::span<const ScriptTestDeclaration> ScriptEngine::GetTests() const noexcept
	{
		return m_State->Declarations.Tests;
	}

	// ---- Simulation ----

	Result<void> ScriptEngine::AttachToWorld(const SystemFilter& include)
	{
		ScriptEngineState& state = *m_State;
		World* world = state.Specification.Scene;
		if (state.Specification.Mode != ScriptMode::Simulation || world == nullptr)
		{
			return Error("only a simulation script engine attaches to a world");
		}
		if (!state.Frozen)
		{
			return Error("attach the script engine after its scripts are loaded (FinishLoading)");
		}
		SystemScheduler& scheduler = world->GetScheduler();
		if (scheduler.FindSystem(ScriptRuntimeSystem::Name) != nullptr)
		{
			return Error("the world has a script engine already");
		}
		std::vector<size_t> included;
		for (size_t index = 0; index < state.Declarations.Systems.size(); ++index)
		{
			const ScriptSystemDeclaration& system = state.Declarations.Systems[index];
			if (include && !include(system))
			{
				continue;
			}
			included.push_back(index);
			if (scheduler.FindSystem(system.Name) != nullptr)
			{
				return Error::Format(
					"the script system '{}' ({}:{}) has the name of a system the world has already", system.Name,
					system.Location.File, system.Location.Line);
			}
		}
		const Ref<ScriptEngine> self = shared_from_this();
		if (Result<void> added = scheduler.AddSystem(CreateScope<ScriptRuntimeSystem>(self)); !added)
		{
			return added;
		}
		if (Result<void> added = scheduler.AddSystem(CreateScope<ScriptSceneSystem>(self)); !added)
		{
			return added;
		}
		for (const size_t index : included)
		{
			if (Result<void> added = scheduler.AddSystem(CreateScope<ScriptSystem>(self, index)); !added)
			{
				return added;
			}
		}
		return {};
	}

	ScriptEngine* ScriptEngine::Find(World& world)
	{
		auto* runtime = dynamic_cast<ScriptRuntimeSystem*>(world.GetScheduler().FindSystem(ScriptRuntimeSystem::Name));
		return runtime != nullptr ? &runtime->GetEngine() : nullptr;
	}

	void ScriptEngine::SetInputSource(InputSource* source) noexcept
	{
		m_State->Source = source;
	}

	InputSource* ScriptEngine::GetInputSource() const noexcept
	{
		return m_State->Source;
	}

	InputState& ScriptEngine::GetInput() noexcept
	{
		return m_State->Input;
	}

	void ScriptEngine::RequestSceneLoad(Ref<const SceneAsset> scene, std::string path)
	{
		GB_CORE_ASSERT(scene != nullptr, "a scene to load");
		m_State->PendingScene = std::move(scene);
		m_State->PendingScenePath = std::move(path);
	}

	void ScriptEngine::ApplyPendingScene()
	{
		const Ref<const SceneAsset> scene = std::exchange(m_State->PendingScene, nullptr);
		World* world = m_State->Specification.Scene;
		if (scene == nullptr || world == nullptr)
		{
			return;
		}
		const std::string& path = m_State->PendingScenePath;
		const std::vector<EntityData>& entities = scene->GetData().Entities;
		// Tried on an empty world first, so that a scene that cannot be spawned leaves the current one as it is.
		World trial(world->GetTypeRegistry());
		if (const Result<std::vector<Entity>> spawned = SpawnEntities(trial, entities); !spawned)
		{
			ScriptError error;
			error.Message = std::format("cannot load the scene '{}': {}", path, spawned.GetError().Message);
			error.Context = "World:LoadScene";
			error.Tick = world->GetTick();
			ReportError(std::move(error));
			return;
		}
		for (const Entity root : world->GetRoots())
		{
			world->DestroyEntity(root);
		}
		// The bodies of the old scene go before those of the new one come, which may have the same UUIDs. The new
		// scene's bodies exist before its first system runs (D-103).
		PhysicsWorld* physics = PhysicsWorld::Find(*world);
		if (physics != nullptr)
		{
			physics->Sync(*world);
		}
		const Result<std::vector<Entity>> spawned = SpawnEntities(*world, entities);
		GB_CORE_VERIFY(
			spawned.HasValue(), "spawning a checked scene failed: {}", spawned ? "" : spawned.GetError().Message);
		if (physics != nullptr)
		{
			physics->Sync(*world);
		}
		if (RenderExtractionSystem* extraction = RenderExtractionSystem::Find(*world); extraction != nullptr)
		{
			extraction->ResetHistory(); // nothing moves from the old scene's places
		}
		if (AudioWorld* audio = AudioWorld::Find(*world); audio != nullptr)
		{
			audio->OnSceneLoad(); // sounds that persist go on
		}
		m_State->LoadedScenes.push_back(path);
	}

	std::span<const std::string> ScriptEngine::GetLoadedScenes() const noexcept
	{
		return m_State->LoadedScenes;
	}

	DebugDrawList& ScriptEngine::GetDebugDraw() noexcept
	{
		World* world = m_State->Specification.Scene;
		RenderExtractionSystem* extraction = world != nullptr ? RenderExtractionSystem::Find(*world) : nullptr;
		return extraction != nullptr ? extraction->GetDebugDraw() : m_State->DebugShapes;
	}

	// ---- State ----

	ScriptMode ScriptEngine::GetMode() const noexcept
	{
		return m_State->Specification.Mode;
	}

	World* ScriptEngine::GetWorld() const noexcept
	{
		return m_State->Specification.Scene;
	}

	TypeRegistry& ScriptEngine::GetTypeRegistry() const noexcept
	{
		return *m_State->Types;
	}

	const ScriptEngineSpecification& ScriptEngine::GetSpecification() const noexcept
	{
		return m_State->Specification;
	}

	Random& ScriptEngine::GetRandom() noexcept
	{
		World* world = m_State->Specification.Scene;
		return world != nullptr ? world->GetRandom() : m_State->OwnRandom;
	}

	size_t ScriptEngine::GetMemoryUsage() const noexcept
	{
		return m_State->MemoryUsed;
	}

	std::span<const ScriptError> ScriptEngine::GetErrors() const noexcept
	{
		return m_State->Errors;
	}

	void ScriptEngine::ReportError(ScriptError error)
	{
		GB_ERROR("[script] {}: {}", error.Context, error.Message);
		if (!error.Traceback.empty())
		{
			GB_TRACE("[script] {}", error.Traceback);
		}
		m_State->Errors.push_back(std::move(error));
	}

	void ScriptEngine::ReportDataLoss(std::string_view source, std::span<const std::string> lines)
	{
		if (lines.empty() || m_State->DataLossSources.contains(source))
		{
			return;
		}
		m_State->DataLossSources.emplace(source);
		m_State->DataLoss.insert(m_State->DataLoss.end(), lines.begin(), lines.end());
	}

	std::span<const std::string> ScriptEngine::GetDataLoss() const noexcept
	{
		return m_State->DataLoss;
	}

	lua_State* ScriptEngine::GetLuaState() const noexcept
	{
		return m_State->Lua;
	}
}

// ---- What LuaUser.h declares ----

void gb_lua_count_work(lua_State* L, size_t units)
{
	Gambit::ScriptEngineState& state = Gambit::GetState(L);
	if (!Gambit::AddWork(state, units))
	{
		Gambit::RaiseWorkLimit(state, L);
	}
}

void gb_lua_note_work(lua_State* L, size_t units)
{
	if (L == nullptr)
	{
		Gambit::s_UnattributedWork += units; // the next call with a state adds it
		return;
	}
	// A state that is being created has no engine yet.
	Gambit::ScriptEngineState* state = *static_cast<Gambit::ScriptEngineState**>(lua_getextraspace(L));
	if (state != nullptr && !Gambit::AddWork(*state, units))
	{
		Gambit::TightenWatchdog(L);
	}
}

void gb_lua_note_collection(lua_State* L)
{
	const Gambit::ScriptEngineState* state = *static_cast<Gambit::ScriptEngineState**>(lua_getextraspace(L));
	if (state != nullptr)
	{
		gb_lua_note_work(L, state->MemoryUsed / Gambit::CollectedBytesPerUnit);
	}
}

const char* gb_lua_tolstring(lua_State* L, int index, size_t* size)
{
	size_t length = 0;
	const char* text = (lua_tolstring)(L, index, &length);
	gb_lua_note_work(L, length / Gambit::ReadBytesPerUnit);
	if (size != nullptr)
	{
		*size = length;
	}
	return text;
}

int gb_lua_ref(lua_State* L, int table)
{
	const Gambit::MemoryExemption exemption(Gambit::GetState(L));
	return (luaL_ref)(L, table);
}

void gb_lua_checkstack(lua_State* L, int size, const char* message)
{
	const Gambit::MemoryExemption exemption(Gambit::GetState(L));
	(luaL_checkstack)(L, size, message);
}

const char* gb_lua_pushfstring(lua_State* L, const char* format, ...)
{
	const Gambit::MemoryExemption exemption(Gambit::GetState(L));
	std::va_list arguments;
	va_start(arguments, format);
	const char* text = lua_pushvfstring(L, format, arguments);
	va_end(arguments);
	return text;
}
