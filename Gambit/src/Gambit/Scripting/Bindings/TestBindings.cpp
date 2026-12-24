#include "gbpch.h"

#include "Gambit/Core/Utf8.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/Bindings/InputArguments.h"
#include "Gambit/Scripting/Bindings/MissingMembers.h"
#include "Gambit/Scripting/Bindings/TestContext.h"

#include <cmath>

// The test context of Lua tests (D-041, D-095): advancing the simulation, driving input and checking expectations.
// A failed expectation is recorded with its line and the test goes on; running out of time or work, and t:Skip, stop
// the test in a way that pcall cannot catch.

namespace Gambit
{
	namespace Bindings
	{
		void TestRun::RecordHash()
		{
			Hashes.emplace_back(Scene->GetTick(), Scene->ComputeStateHash());
		}

		std::string_view WithoutLocation(std::string_view message) noexcept
		{
			constexpr size_t MaxLocation = 1024;
			for (;;)
			{
				const std::string_view start = message.substr(0, MaxLocation);
				const std::string_view line = start.substr(0, start.find('\n'));
				size_t words = std::string_view::npos; // where they begin behind "<chunk>:<line>: "
				for (size_t colon = line.find(':'); colon != std::string_view::npos; colon = line.find(':', colon + 1))
				{
					const size_t end = line.find_first_not_of("0123456789", colon + 1);
					if (end == std::string_view::npos || end == colon + 1 || !line.substr(end).starts_with(": "))
					{
						continue;
					}
					// A script file, a chunk that `load` compiled from text, or one with a name in parentheses.
					const std::string_view chunk = line.substr(0, colon);
					const bool isFile = chunk.ends_with(".lua")
						&& (chunk.starts_with("Scripts/") || chunk.starts_with("Tests/")
					        || chunk.starts_with("Gambit/Lua/"));
					if (isFile || chunk.starts_with("[string \"") || (chunk.starts_with('(') && chunk.ends_with(')')))
					{
						words = end + 2;
					}
					break;
				}
				if (words == std::string_view::npos)
				{
					return message;
				}
				message.remove_prefix(words);
			}
		}
	}

	namespace
	{
		using Bindings::RequireTestRun;
		using Bindings::ScriptTestContext;
		using Bindings::TestRun;

		constexpr size_t MaxTextBytes = 2000;    // of one message, value or log line
		constexpr size_t MaxLogBytes = 64 << 10; // of all log lines of a test
		constexpr size_t MaxRenderedEntries = 20;
		constexpr int MaxRenderDepth = 3;
		constexpr int MaxEqualDepth = 16;
		// What a tick costs besides the scripts it runs: it bounds how long a test can keep the runner busy. An entity
		// takes the engine's own systems about as long as 50 instructions take a script (Release); fewer are charged,
		// so that a hundred thousand entities can run for a while. Hashing the state costs more, but is not charged:
		// a test must not run out of work because someone checks its determinism.
		constexpr uint64_t WorkPerTick = 1000;
		constexpr uint64_t WorkPerEntity = 20;
		// The work (CountScriptWork) of what the functions of `t` do in C++, which a test may repeat as it likes:
		// putting a value into words, looking at one entry of a table for that, and trying the bindings of an action.
		constexpr uint64_t DescribeWork = 100;
		constexpr uint64_t RenderEntryWork = 10;
		constexpr uint64_t InputWork = 500;

		// Copies no more than it keeps: scripts make strings of any length.
		std::string Truncate(std::string_view text)
		{
			if (text.size() <= MaxTextBytes)
			{
				return EscapeInvalidUtf8(text);
			}
			size_t kept = MaxTextBytes;
			for (size_t back = 0; back < 3 && (static_cast<unsigned char>(text[kept]) & 0xC0u) == 0x80u; ++back)
			{
				--kept; // not in the middle of a character
			}
			return std::format("{}... ({} bytes)", EscapeInvalidUtf8(text.substr(0, kept)), text.size());
		}

		// The string at `index`; it lives as long as the value stays on the stack.
		std::string_view ReadString(lua_State* lua, int index)
		{
			size_t size = 0;
			const char* text = lua_tolstring(lua, index, &size);
			return text != nullptr ? std::string_view(text, size) : std::string_view();
		}

		void Render(lua_State* lua, int index, int depth, std::string& out);

		// "{1, 2, x = 3}": the sequence first, then the other string and number keys in order.
		void RenderTable(lua_State* lua, int index, int depth, std::string& out)
		{
			if (depth >= MaxRenderDepth)
			{
				out += "{...}";
				return;
			}
			luaL_checkstack(lua, 4, "too deeply nested");
			ScriptEngine& engine = GetScriptEngine(lua);
			const auto length = static_cast<lua_Integer>(lua_rawlen(lua, index));
			std::vector<std::pair<std::string, std::string>> named;
			lua_pushnil(lua);
			while (lua_next(lua, index) != 0)
			{
				CountScriptWork(engine, RenderEntryWork);
				const bool inSequence =
					lua_isinteger(lua, -2) != 0 && lua_tointeger(lua, -2) >= 1 && lua_tointeger(lua, -2) <= length;
				if (!inSequence && named.size() < MaxTextBytes)
				{
					std::string key;
					if (lua_type(lua, -2) == LUA_TSTRING)
					{
						key = Truncate(ReadString(lua, -2));
					}
					else
					{
						key = "[";
						Render(lua, lua_absindex(lua, -2), MaxRenderDepth, key);
						key += "]";
					}
					std::string value;
					Render(lua, lua_absindex(lua, -1), depth + 1, value);
					named.emplace_back(std::move(key), std::move(value));
				}
				lua_pop(lua, 1);
			}
			std::ranges::sort(named);
			out += '{';
			size_t written = 0;
			const auto separate = [&] {
				out += written++ == 0 ? "" : ", ";
				return written <= MaxRenderedEntries && out.size() <= MaxTextBytes;
			};
			for (lua_Integer element = 1; element <= length; ++element)
			{
				if (!separate())
				{
					out += "...}";
					return;
				}
				lua_rawgeti(lua, index, element);
				Render(lua, lua_absindex(lua, -1), depth + 1, out);
				lua_pop(lua, 1);
			}
			for (const auto& [key, value] : named)
			{
				if (!separate())
				{
					out += "...}";
					return;
				}
				out += std::format("{} = {}", key, value);
			}
			out += '}';
		}

		// Appends the value at `index` (absolute) as a message shows it.
		void Render(lua_State* lua, int index, int depth, std::string& out)
		{
			if (out.size() > MaxTextBytes)
			{
				return;
			}
			luaL_checkstack(lua, 4, "too deeply nested");
			switch (lua_type(lua, index))
			{
				case LUA_TSTRING:
					out += std::format("\"{}\"", Truncate(ReadString(lua, index)));
					return;
				case LUA_TTABLE:
					if (luaL_getmetafield(lua, index, "__tostring") == LUA_TNIL)
					{
						RenderTable(lua, index, depth, out);
						return;
					}
					lua_pop(lua, 1);
					break;
				default:
					break;
			}
			size_t size = 0;
			const char* text = luaL_tolstring(lua, index, &size);
			out += Truncate(std::string_view(text, size));
			lua_pop(lua, 1);
		}

		// The value as a message shows it; strings as they are when `raw`.
		std::string Describe(const sol::object& value, bool raw = false)
		{
			lua_State* lua = value.lua_state();
			if (lua == nullptr || !value.valid())
			{
				return "nil";
			}
			CountScriptWork(GetScriptEngine(lua), DescribeWork);
			luaL_checkstack(lua, 2, "describing a value");
			value.push(lua);
			std::string out;
			if (raw && lua_type(lua, -1) == LUA_TSTRING)
			{
				out = Truncate(ReadString(lua, -1));
			}
			else
			{
				Render(lua, lua_absindex(lua, -1), 0, out);
			}
			lua_pop(lua, 1);
			return Truncate(out);
		}

		// Equal as `==` says, or plain tables (without metatables) with equal contents.
		bool Equal(ScriptEngine& engine, lua_State* lua, int a, int b, int depth)
		{
			if (lua_compare(lua, a, b, LUA_OPEQ) != 0)
			{
				return true;
			}
			if (depth >= MaxEqualDepth || !lua_istable(lua, a) || !lua_istable(lua, b))
			{
				return false;
			}
			luaL_checkstack(lua, 6, "too deeply nested");
			for (const int table : { a, b })
			{
				if (lua_getmetatable(lua, table) != 0)
				{
					const bool plain = Bindings::IsMemberGuard(lua, -1);
					lua_pop(lua, 1);
					if (!plain)
					{
						return false;
					}
				}
			}
			size_t count = 0;
			lua_pushnil(lua);
			while (lua_next(lua, a) != 0)
			{
				CountScriptWork(engine, 1);
				++count;
				lua_pushvalue(lua, -2);
				lua_rawget(lua, b);
				const int top = lua_gettop(lua);
				if (!Equal(engine, lua, top - 1, top, depth + 1))
				{
					lua_pop(lua, 3);
					return false;
				}
				lua_pop(lua, 2);
			}
			lua_pushnil(lua);
			while (lua_next(lua, b) != 0)
			{
				CountScriptWork(engine, 1);
				if (count == 0)
				{
					lua_pop(lua, 2);
					return false;
				}
				--count;
				lua_pop(lua, 1);
			}
			return count == 0;
		}

		struct Components
		{
			std::string_view Type;
			std::array<double, 4> Values{};
			size_t Count = 0;
		};

		template<typename Vector>
		Components ComponentsOf(std::string_view type, const Vector& vector, size_t count)
		{
			Components components{ type, {}, count };
			for (size_t index = 0; index < count; ++index)
			{
				components.Values[index] = static_cast<double>(vector[static_cast<int>(index)]);
			}
			return components;
		}

		// The numbers that t:ExpectNear compares.
		std::optional<Components> ReadComponents(const sol::object& value)
		{
			if (value.get_type() == sol::type::number)
			{
				return Components{ "number", { value.as<double>() }, 1 };
			}
			if (value.is<ScriptVec2>())
			{
				return ComponentsOf("Vec2", value.as<const ScriptVec2&>().Get(), 2);
			}
			if (value.is<ScriptVec3>())
			{
				return ComponentsOf("Vec3", value.as<const ScriptVec3&>().Get(), 3);
			}
			if (value.is<ScriptVec4>())
			{
				return ComponentsOf("Vec4", value.as<const ScriptVec4&>().Get(), 4);
			}
			if (value.is<ScriptColor>())
			{
				return ComponentsOf("Color", value.as<const ScriptColor&>().Get(), 4);
			}
			if (value.is<ScriptQuat>())
			{
				const glm::quat quat = value.as<const ScriptQuat&>().Get();
				return Components{ "Quat", { quat.x, quat.y, quat.z, quat.w }, 4 };
			}
			return std::nullopt;
		}

		// The run of `t` for a method that checks something.
		TestRun& Checking(const ScriptTestContext& context, lua_State* lua)
		{
			TestRun& run = RequireTestRun(context, lua);
			++run.Expectations;
			return run;
		}

		// The simulated input, for a method that changes it.
		TestInput& Driving(const ScriptTestContext& context, lua_State* lua)
		{
			TestRun& run = RequireTestRun(context, lua);
			CountScriptWork(*run.Engine, InputWork);
			return run.Input;
		}

		LuaTestMessage MakeMessage(const TestRun& run, lua_State* lua, std::string text)
		{
			const ScriptLocation location = GetCallerLocation(lua);
			LuaTestMessage message;
			message.File = location.File;
			message.Line = location.Line;
			message.Message = std::move(text);
			message.Tick = run.Scene->GetTick();
			return message;
		}

		// Records a failed expectation: `what` and, when given, the test's own words.
		bool Fail(TestRun& run, lua_State* lua, std::string what, const sol::object& note)
		{
			if (note.valid())
			{
				what += std::format(": {}", Describe(note, true));
			}
			if (run.Failures.size() >= MaxLuaTestMessages)
			{
				++run.DroppedFailures;
				return false;
			}
			run.Failures.push_back(MakeMessage(run, lua, std::move(what)));
			return false;
		}

		[[noreturn]] void Stop(TestRun& run, lua_State* lua, std::string why, bool isError = false)
		{
			if (!run.Stopped.has_value())
			{
				run.Stopped = MakeMessage(run, lua, why);
				run.Stopped->IsError = isError;
			}
			Bindings::AbortRunningCall(*run.Engine, lua);
			throw ScriptException(why);
		}

		// Runs one tick of the simulation inside the test's call. Its systems have budgets of their own.
		void Advance(TestRun& run, lua_State* lua)
		{
			if (run.InTick)
			{
				Stop(run, lua, "t: the simulation cannot be advanced while it is ticking", true);
			}
			if (run.Finished)
			{
				Stop(run, lua, "t: the simulation cannot be advanced once Run has returned", true);
			}
			if (lua != run.Engine->GetLuaState())
			{
				Stop(run, lua, "t: the simulation cannot be advanced from a coroutine", true);
			}
			if (run.Ticks >= run.Settings.Timeout)
			{
				Stop(run, lua, std::format("timed out: the test ran its {} ticks (Timeout)", run.Settings.Timeout));
			}
			if (Bindings::GetTotalScriptWork(*run.Engine) + run.TickWork > run.Settings.MaxWork)
			{
				Stop(
					run, lua,
					std::format("timed out: the test did more work than one test may after {} ticks", run.Ticks));
			}
			if (Bindings::IsCallBudgetExceeded(*run.Engine))
			{
				Bindings::AbortRunningCall(*run.Engine, lua);
				ThrowScriptError("instruction limit exceeded (an endless loop?)");
			}
			run.InTick = true;
			{
				const Bindings::ScopedIsolatedCalls isolate(*run.Engine);
				run.Scene->Tick(run.Settings.Step);
			}
			run.InTick = false;
			++run.Ticks;
			run.TickWork += WorkPerTick + run.Scene->GetEntityCount() * WorkPerEntity;
			if (run.Settings.RecordHashes)
			{
				run.RecordHash();
			}
		}

		uint64_t CheckTickCount(const sol::object& value, std::string_view function, uint64_t fallback)
		{
			if (!value.valid())
			{
				return fallback;
			}
			const std::optional<int64_t> count = ToInteger(value);
			if (!count.has_value() || *count < 0)
			{
				ThrowScriptError("{}: expected a number of ticks (0 or more)", function);
			}
			return static_cast<uint64_t>(*count);
		}

		void CheckFunction(const sol::object& value, std::string_view function)
		{
			if (value.get_type() != sol::type::function)
			{
				ThrowScriptError("{}: expected a function", function);
			}
		}

		bool
		WaitUntil(const ScriptTestContext& context, sol::object condition, sol::object maxTicks, sol::this_state state)
		{
			lua_State* lua = state;
			TestRun& run = Checking(context, lua);
			CheckFunction(condition, "t:WaitUntil");
			const uint64_t limit = CheckTickCount(
				maxTicks, "t:WaitUntil", run.Settings.Timeout - std::min(run.Ticks, run.Settings.Timeout));
			for (uint64_t waited = 0;; ++waited)
			{
				luaL_checkstack(lua, 2, "t:WaitUntil");
				condition.push(lua);
				lua_call(lua, 0, 1);
				const bool reached = lua_toboolean(lua, -1) != 0;
				lua_pop(lua, 1);
				if (reached)
				{
					return true;
				}
				if (waited >= limit)
				{
					break;
				}
				Advance(RequireTestRun(context, lua), lua);
			}
			return Fail(
				run, lua, std::format("t:WaitUntil: the condition is still false after {} ticks", limit),
				sol::object());
		}

		// The string.find of the standard library.
		bool Matches(lua_State* lua, std::string_view text, std::string_view pattern)
		{
			luaL_checkstack(lua, 5, "t:ExpectError");
			lua_getfield(lua, LUA_REGISTRYINDEX, LUA_LOADED_TABLE);
			lua_getfield(lua, -1, LUA_STRLIBNAME);
			lua_getfield(lua, -1, "find");
			lua_pushlstring(lua, text.data(), text.size());
			lua_pushlstring(lua, pattern.data(), pattern.size());
			lua_call(lua, 2, 1);
			const bool found = !lua_isnil(lua, -1);
			lua_pop(lua, 3);
			return found;
		}

		bool ExpectError(
			const ScriptTestContext& context, sol::object function, sol::object pattern, sol::object note,
			sol::this_state state)
		{
			lua_State* lua = state;
			TestRun& run = Checking(context, lua);
			CheckFunction(function, "t:ExpectError");
			const std::optional<std::string> wanted =
				GetOptionalArgument<std::string>(pattern, "t:ExpectError: pattern", "a Lua pattern");
			luaL_checkstack(lua, 3, "t:ExpectError");
			function.push(lua);
			const int status = lua_pcall(lua, 0, 0, 0);
			// The watchdog and a stopped test are not the error that was expected.
			if (run.Stopped.has_value() || run.SkipReason.has_value() || Bindings::IsCallBudgetExceeded(*run.Engine))
			{
				if (status != LUA_OK)
				{
					lua_error(lua);
				}
				return false;
			}
			if (status == LUA_OK)
			{
				return Fail(run, lua, "t:ExpectError: the function raised no error", note);
			}
			size_t size = 0;
			const char* text = luaL_tolstring(lua, -1, &size);
			const std::string_view message = Bindings::WithoutLocation(std::string_view(text, size));
			const bool matches = !wanted.has_value() || Matches(lua, message, *wanted);
			if (!matches)
			{
				Fail(
					run, lua,
					std::format(
						"t:ExpectError: expected an error matching \"{}\", got \"{}\"", Truncate(*wanted),
						Truncate(message)),
					note);
			}
			lua_pop(lua, 2);
			return matches;
		}

		bool ExpectNear(
			const ScriptTestContext& context, sol::object actual, sol::object expected, sol::object tolerance,
			sol::object note, sol::this_state state)
		{
			TestRun& run = Checking(context, state);
			const std::optional<double> epsilon =
				GetOptionalArgument<double>(tolerance, "t:ExpectNear: tolerance", "a number");
			const double limit = epsilon.value_or(1.0e-5);
			if (!(limit >= 0.0))
			{
				ThrowScriptError("t:ExpectNear: the tolerance must not be negative or NaN");
			}
			const std::optional<Components> a = ReadComponents(actual);
			const std::optional<Components> b = ReadComponents(expected);
			if (!a.has_value() || !b.has_value() || a->Type != b->Type)
			{
				ThrowScriptError(
					"t:ExpectNear: expected two numbers or two vectors, quaternions or colors of one type");
			}
			bool near = true;
			for (size_t index = 0; index < a->Count; ++index)
			{
				// Written so that NaN is near nothing and an infinity near itself only.
				near = near
					&& (a->Values[index] == b->Values[index]
				        || (std::isfinite(a->Values[index]) && std::isfinite(b->Values[index])
				            && std::abs(a->Values[index] - b->Values[index]) <= limit));
			}
			return near
				|| Fail(
					   run, state,
					   std::format(
						   "t:ExpectNear: expected {} within {}, got {}", Describe(expected), limit, Describe(actual)),
					   note);
		}

		size_t CheckGamepad(const sol::object& value, std::string_view function)
		{
			return value.valid() ? Bindings::CheckGamepads(value, function).first : 0;
		}

		void CheckInput(const Result<void>& result, std::string_view function)
		{
			if (!result)
			{
				ThrowScriptError("{}: {}", function, result.GetError().Message);
			}
		}

		float CheckFinite(double value, std::string_view function)
		{
			const auto narrowed = static_cast<float>(value);
			if (!std::isfinite(narrowed))
			{
				ThrowScriptError("{}: expected a finite number", function);
			}
			return narrowed;
		}

		glm::vec2 CheckVector(const ScriptVec2& value, std::string_view function)
		{
			const glm::vec2 vector = value.Get();
			if (!std::isfinite(vector.x) || !std::isfinite(vector.y))
			{
				ThrowScriptError("{}: expected a finite vector", function);
			}
			return vector;
		}

		void BindTesting(ScriptBindingContext& context)
		{
			using Context = const ScriptTestContext&;
			sol::usertype<ScriptTestContext> type =
				context.NewType<ScriptTestContext>("TestContext", sol::no_constructor);
			context.GetGlobals()["TestContext"] = sol::lua_nil;               // made by the runner only
			context.GetLua().registry()[Bindings::TestContextTypeKey] = type; // for the helpers of other modules

			type["World"] = sol::readonly_property([](Context self, sol::this_state state) {
				RequireTestRun(self, state);
				return sol::state_view(state).registry().get<sol::object>(Bindings::WorldObjectKey);
			});

			type["Tick"] = [](Context self, sol::object count, sol::this_state state) {
				RequireTestRun(self, state);
				for (uint64_t left = CheckTickCount(count, "t:Tick", 1); left > 0; --left)
				{
					Advance(RequireTestRun(self, state), state);
				}
			};
			type["WaitUntil"] = &WaitUntil;
			type["RecordReplay"] = [](Context self, sol::this_state state) {
				TestRun& run = Checking(self, state);
				if (run.Ticks > 0)
				{
					ThrowScriptError("t:RecordReplay: call it before the first tick");
				}
				run.ReplayRequested = true;
				if (!run.Settings.RecordHashes)
				{
					run.Settings.RecordHashes = true;
					run.RecordHash();
				}
			};

			type["Press"] = [](Context self, std::string_view action, sol::this_state state) {
				CheckInput(Driving(self, state).Press(action), "t:Press");
			};
			type["Release"] = [](Context self, std::string_view action, sol::this_state state) {
				CheckInput(Driving(self, state).Release(action), "t:Release");
			};
			type["SetAxis"] = [](Context self, std::string_view action, double value, sol::this_state state) {
				CheckInput(Driving(self, state).SetAxis(action, CheckFinite(value, "t:SetAxis")), "t:SetAxis");
			};
			type["SetAxis2D"] = [](Context self, std::string_view action, const ScriptVec2& value,
			                       sol::this_state state) {
				CheckInput(Driving(self, state).SetAxis2D(action, CheckVector(value, "t:SetAxis2D")), "t:SetAxis2D");
			};
			type["PressKey"] = [](Context self, sol::object key, sol::this_state state) {
				Driving(self, state).SetKey(Bindings::CheckKey(key, "t:PressKey"), true);
			};
			type["ReleaseKey"] = [](Context self, sol::object key, sol::this_state state) {
				Driving(self, state).SetKey(Bindings::CheckKey(key, "t:ReleaseKey"), false);
			};
			type["PressMouse"] = [](Context self, sol::object button, sol::this_state state) {
				Driving(self, state).SetMouseButton(Bindings::CheckMouseButton(button, "t:PressMouse"), true);
			};
			type["ReleaseMouse"] = [](Context self, sol::object button, sol::this_state state) {
				Driving(self, state).SetMouseButton(Bindings::CheckMouseButton(button, "t:ReleaseMouse"), false);
			};
			type["SetMousePosition"] = [](Context self, const ScriptVec2& position, sol::this_state state) {
				Driving(self, state).SetMousePosition(CheckVector(position, "t:SetMousePosition"));
			};
			type["MoveMouse"] = [](Context self, const ScriptVec2& delta, sol::this_state state) {
				Driving(self, state).MoveMouse(CheckVector(delta, "t:MoveMouse"));
			};
			type["Scroll"] = [](Context self, const ScriptVec2& steps, sol::this_state state) {
				Driving(self, state).Scroll(CheckVector(steps, "t:Scroll"));
			};
			type["PressGamepadButton"] = [](Context self, sol::object button, sol::object gamepad,
			                                sol::this_state state) {
				Driving(self, state)
					.SetGamepadButton(
						CheckGamepad(gamepad, "t:PressGamepadButton"),
						Bindings::CheckCode(button, "t:PressGamepadButton", "GamepadButton", 0, GamepadButton::Count),
						true);
			};
			type["ReleaseGamepadButton"] = [](Context self, sol::object button, sol::object gamepad,
			                                  sol::this_state state) {
				Driving(self, state)
					.SetGamepadButton(
						CheckGamepad(gamepad, "t:ReleaseGamepadButton"),
						Bindings::CheckCode(button, "t:ReleaseGamepadButton", "GamepadButton", 0, GamepadButton::Count),
						false);
			};
			type["SetGamepadAxis"] = [](Context self, sol::object axis, double value, sol::object gamepad,
			                            sol::this_state state) {
				Driving(self, state)
					.SetGamepadAxis(
						CheckGamepad(gamepad, "t:SetGamepadAxis"),
						Bindings::CheckCode(axis, "t:SetGamepadAxis", "GamepadAxis", 0, GamepadAxis::Count),
						CheckFinite(value, "t:SetGamepadAxis"));
			};

			type["Expect"] = [](Context self, sol::object condition, sol::object note, sol::this_state state) {
				TestRun& run = Checking(self, state);
				const bool truthy =
					condition.valid() && !(condition.get_type() == sol::type::boolean && !condition.as<bool>());
				return truthy || Fail(run, state, "t:Expect: the condition does not hold", note);
			};
			type["ExpectTrue"] = [](Context self, sol::object value, sol::object note, sol::this_state state) {
				TestRun& run = Checking(self, state);
				return (value.get_type() == sol::type::boolean && value.as<bool>())
					|| Fail(run, state, std::format("t:ExpectTrue: expected true, got {}", Describe(value)), note);
			};
			type["ExpectFalse"] = [](Context self, sol::object value, sol::object note, sol::this_state state) {
				TestRun& run = Checking(self, state);
				return (value.get_type() == sol::type::boolean && !value.as<bool>())
					|| Fail(run, state, std::format("t:ExpectFalse: expected false, got {}", Describe(value)), note);
			};
			type["ExpectEq"] = [](Context self, sol::object actual, sol::object expected, sol::object note,
			                      sol::this_state state) {
				TestRun& run = Checking(self, state);
				lua_State* lua = state;
				if (lua_gettop(lua) < 3) // `t` and two values
				{
					ThrowScriptError(
						"t:ExpectEq: expected two values, the actual and the expected one (a call without a result "
						"gives none; write nil for nil)");
				}
				luaL_checkstack(lua, 2, "t:ExpectEq");
				// An absent argument has no state to push from.
				const auto push = [lua](const sol::object& value) {
					if (value.valid())
					{
						value.push(lua);
					}
					else
					{
						lua_pushnil(lua);
					}
				};
				push(actual);
				push(expected);
				const int top = lua_gettop(lua);
				const bool equal = Equal(*run.Engine, lua, top - 1, top, 0);
				lua_pop(lua, 2);
				return equal
					|| Fail(
						   run, lua,
						   std::format("t:ExpectEq: expected {}, got {}", Describe(expected), Describe(actual)), note);
			};
			type["ExpectNear"] = &ExpectNear;
			type["ExpectError"] = &ExpectError;

			type["Log"] = [](Context self, sol::variadic_args values) {
				lua_State* lua = values.lua_state();
				TestRun& run = RequireTestRun(self, lua);
				std::string line;
				for (const auto& value : values)
				{
					if (line.size() > MaxTextBytes)
					{
						break;
					}
					line += line.empty() ? "" : " ";
					line += Describe(value.get<sol::object>(), true);
				}
				line = Truncate(line);
				if (run.LogBytes > MaxLogBytes)
				{
					return;
				}
				run.LogBytes += line.size() + 1;
				run.Log.push_back(run.LogBytes > MaxLogBytes ? "(further log lines are dropped)" : std::move(line));
			};
			type["Skip"] = [](Context self, sol::object reason, sol::this_state state) {
				TestRun& run = RequireTestRun(self, state);
				run.SkipReason = reason.valid() ? Describe(reason, true) : std::string("skipped by the test");
				Bindings::AbortRunningCall(*run.Engine, state);
				ThrowScriptError("t:Skip: {}", *run.SkipReason);
			};
		}

		void DocumentTesting(ApiRegistry& registry)
		{
			const auto method = [&](std::string_view name, std::string_view signature, std::string_view description,
			                        std::string_view example) {
				registry.Document(
					std::format("TestContext:{}", name), ApiEntryKind::Method, std::format("TestContext:{}", signature),
					description, example);
			};
			registry.Document(
				"TestContext", ApiEntryKind::Type, "TestContext",
				"The argument `t` of a test's Run function (Test). A failed expectation is recorded with its line and "
				"the test goes on; an error stops it. Expectations return whether they held.",
				"Test(\"spin\", { Run = function(t) t:Tick(60) end })");
			registry.Document(
				"TestContext.World", ApiEntryKind::Property, "TestContext.World: World",
				"The world of the test, the one its systems run on.", "local e = t.World:Spawn(\"Probe\")");
			method("Tick", "Tick(count?: integer)", "Runs fixed simulation ticks (default 1).", "t:Tick(60)");
			method(
				"WaitUntil", "WaitUntil(condition: fun(): any, maxTicks?: integer) -> boolean",
				"Ticks until the condition is true; a failure after maxTicks (default: what is left of Timeout).",
				"t:WaitUntil(function() return door.State == \"Open\" end, 120)");
			method(
				"RecordReplay", "RecordReplay()",
				"Runs the test a second time and fails it when the state hash of any tick, the outcome or the log "
				"differs. Call it before the first tick.",
				"t:RecordReplay()");
			method(
				"Press", "Press(action: string)",
				"Holds a Button action down, through its first binding that can be pressed. The next tick reads it.",
				"t:Press(\"Jump\") t:Tick(1)");
			method("Release", "Release(action: string)", "Lets go of an action.", "t:Release(\"Jump\")");
			method(
				"SetAxis", "SetAxis(action: string, value: number)",
				"Holds an Axis1D action at a value; 0 releases it. An error when no binding can produce the value.",
				"t:SetAxis(\"Throttle\", 0.5)");
			method(
				"SetAxis2D", "SetAxis2D(action: string, value: Vec2)",
				"Holds an Axis2D action at a value; a zero vector releases it.", "t:SetAxis2D(\"Move\", Vec2(0, 1))");
			method("PressKey", "PressKey(key: Key)", "Holds a key down.", "t:PressKey(Key.Space)");
			method("ReleaseKey", "ReleaseKey(key: Key)", "Lets go of a key.", "t:ReleaseKey(Key.Space)");
			method(
				"PressMouse", "PressMouse(button: MouseButton)", "Holds a mouse button down.",
				"t:PressMouse(MouseButton.Left)");
			method(
				"ReleaseMouse", "ReleaseMouse(button: MouseButton)", "Lets go of a mouse button.",
				"t:ReleaseMouse(MouseButton.Left)");
			method(
				"SetMousePosition", "SetMousePosition(position: Vec2)",
				"Puts the mouse at a position in window pixels without moving it (no mouse delta).",
				"t:SetMousePosition(Vec2(640, 360))");
			method(
				"MoveMouse", "MoveMouse(delta: Vec2)",
				"Moves the mouse: the position changes and the next tick reads the movement.",
				"t:MoveMouse(Vec2(10, 0))");
			method(
				"Scroll", "Scroll(steps: Vec2)", "Turns the scroll wheel for the next tick.", "t:Scroll(Vec2(0, 1))");
			method(
				"PressGamepadButton", "PressGamepadButton(button: GamepadButton, gamepad?: integer)",
				"Holds a button of a gamepad (1 to 4, default 1) down; the gamepad is connected from then on.",
				"t:PressGamepadButton(GamepadButton.A)");
			method(
				"ReleaseGamepadButton", "ReleaseGamepadButton(button: GamepadButton, gamepad?: integer)",
				"Lets go of a gamepad button.", "t:ReleaseGamepadButton(GamepadButton.A)");
			method(
				"SetGamepadAxis", "SetGamepadAxis(axis: GamepadAxis, value: number, gamepad?: integer)",
				"Holds a gamepad axis at a value in [-1, 1] (triggers [0, 1]).",
				"t:SetGamepadAxis(GamepadAxis.LeftX, -1)");
			method(
				"Expect", "Expect(condition: any, message?: any) -> boolean",
				"Fails unless the condition is true in Lua's sense (not nil and not false).",
				"t:Expect(entity:IsValid(), \"destroyed too early\")");
			method(
				"ExpectTrue", "ExpectTrue(value: any, message?: any) -> boolean", "Fails unless the value is true.",
				"t:ExpectTrue(Input.IsDown(\"Jump\"))");
			method(
				"ExpectFalse", "ExpectFalse(value: any, message?: any) -> boolean", "Fails unless the value is false.",
				"t:ExpectFalse(entity:IsValid())");
			method(
				"ExpectEq", "ExpectEq(actual: any, expected: any, message?: any) -> boolean",
				"Fails unless the values are equal (==); plain tables are compared by their contents.",
				"t:ExpectEq(world:Count(\"Coin\"), 3)");
			method(
				"ExpectNear", "ExpectNear(actual: any, expected: any, tolerance?: number, message?: any) -> boolean",
				"Fails unless two numbers, or each component of two vectors, quaternions or colors, differ by at most "
				"the tolerance (default 1e-5).",
				"t:ExpectNear(transform.Translation, Vec3(1, 0, 0), 0.001)");
			method(
				"ExpectError", "ExpectError(fn: function, pattern?: string, message?: any) -> boolean",
				"Fails unless the function raises an error whose message, without its location, matches the Lua "
				"pattern.",
				"t:ExpectError(function() Data.Get(\"Data/Missing.csv\", \"a\") end, \"Missing\")");
			method(
				"Log", "Log(...: any)", "Adds a line to the test's log, which is shown when the test fails.",
				"t:Log(\"position\", transform.Translation)");
			method(
				"Skip", "Skip(reason?: any)", "Stops the test and reports it as skipped.",
				"t:Skip(\"needs a gamepad\")");
		}
	}

	namespace Bindings
	{
		TestRun& RequireTestRun(const ScriptTestContext& context, lua_State* lua)
		{
			if (context.Run == nullptr || context.Run->Engine == nullptr)
			{
				ThrowScriptError("t: the test has finished");
			}
			TestRun& run = *context.Run;
			if ((run.Stopped.has_value() || run.SkipReason.has_value()) && !run.Finished)
			{
				AbortRunningCall(*run.Engine, lua);
				ThrowScriptError("t: the test has been stopped");
			}
			return run;
		}

		bool RecordExpectation(const ScriptTestContext& context, lua_State* lua, bool held, std::string_view what)
		{
			TestRun& run = Checking(context, lua);
			return held || Fail(run, lua, Truncate(what), sol::lua_nil);
		}

		void PushTestContext(lua_State* state, Ref<TestRun> run)
		{
			sol::stack::push(state, ScriptTestContext{ std::move(run) });
		}

		void RegisterTestApi(ApiRegistry& registry)
		{
			registry.RegisterBinder("Testing", &BindTesting);
			DocumentTesting(registry);
		}
	}
}
