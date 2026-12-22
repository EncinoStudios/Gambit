#include "gbpch.h"

#include "Gambit/Renderer/DebugDraw.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/Bindings/BindingSupport.h"
#include "Gambit/Scripting/Bindings/CoreBindings.h"

// print, Log and Debug (D-041): messages for developers and shapes to draw in the world. None changes the simulation.

namespace Gambit
{
	namespace
	{
		enum class Severity : uint8_t
		{
			Info,
			Warn,
			Error
		};

		// The work of writing a message to the log and of queueing a shape (CountScriptWork).
		constexpr size_t MessageWork = 500;
		constexpr uint64_t ShapeWork = 100;

		// print(...) and Log.Info/Warn/Error(...): the values separated by tabs, with the location of the call.
		template<Severity Level>
		int Write(lua_State* lua)
		{
			const int count = lua_gettop(lua);
			luaL_Buffer buffer;
			luaL_buffinit(lua, &buffer);
			luaL_where(lua, 1);
			luaL_addvalue(&buffer);
			for (int index = 1; index <= count; ++index)
			{
				if (index > 1)
				{
					luaL_addchar(&buffer, '\t');
				}
				luaL_tolstring(lua, index, nullptr);
				luaL_addvalue(&buffer);
			}
			luaL_pushresult(&buffer);
			size_t size = 0;
			const char* text = lua_tolstring(lua, -1, &size);
			gb_lua_count_work(lua, MessageWork + size / 4);
			const std::string_view message(text, size);
			if constexpr (Level == Severity::Info)
			{
				GB_INFO("{}", message);
			}
			else if constexpr (Level == Severity::Warn)
			{
				GB_WARN("{}", message);
			}
			else
			{
				GB_ERROR("{}", message);
			}
			return 0;
		}

		bool IsFinite(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		glm::vec3 CheckPoint(const ScriptVec3& value, std::string_view what)
		{
			const glm::vec3 point = value.Get();
			if (!IsFinite(point))
			{
				ThrowScriptError("{}: the vector is not finite", what);
			}
			return point;
		}

		// The optional color and duration that every shape takes.
		struct Style
		{
			glm::vec4 Color{ 1.0f };
			float Duration = 0.0f;
		};

		Style CheckStyle(
			ScriptEngine& engine, const sol::object& color, const sol::object& duration, std::string_view function)
		{
			CountScriptWork(engine, ShapeWork); // every shape comes here
			Style style;
			if (color.valid())
			{
				if (!color.is<ScriptColor>())
				{
					ThrowScriptError("{}: color: expected a Color or nil", function);
				}
				style.Color = color.as<ScriptColor&>().Get();
			}
			const std::optional<double> seconds =
				GetOptionalArgument<double>(duration, std::format("{}: duration", function), "a number of seconds");
			if (seconds.has_value())
			{
				if (!(*seconds >= 0.0) || !std::isfinite(*seconds))
				{
					ThrowScriptError("{}: the duration must be zero or more seconds", function);
				}
				style.Duration = static_cast<float>(*seconds);
			}
			return style;
		}

		void BindDebug(ScriptBindingContext& context)
		{
			sol::state_view& lua = context.GetLua();
			ScriptEngine* engine = &context.GetEngine();

			sol::table log = lua.create_table();
			context.GetGlobals()["Log"] = log;
			log["Info"] = static_cast<lua_CFunction>(&Write<Severity::Info>);
			log["Warn"] = static_cast<lua_CFunction>(&Write<Severity::Warn>);
			log["Error"] = static_cast<lua_CFunction>(&Write<Severity::Error>);
			context.GetGlobals()["print"] = static_cast<lua_CFunction>(&Write<Severity::Info>);

			sol::table debug = lua.create_table();
			context.GetGlobals()["Debug"] = debug;
			debug["DrawLine"] =
				[engine](const ScriptVec3& from, const ScriptVec3& to, sol::object color, sol::object duration) {
					const Style style = CheckStyle(*engine, color, duration, "Debug.DrawLine");
					engine->GetDebugDraw().DrawLine(
						CheckPoint(from, "Debug.DrawLine"), CheckPoint(to, "Debug.DrawLine"), style.Color,
						style.Duration);
				};
			debug["DrawBox"] = [engine](
								   const ScriptVec3& center, const ScriptVec3& halfExtents, sol::object color,
								   sol::object duration, sol::object rotation) {
				const Style style = CheckStyle(*engine, color, duration, "Debug.DrawBox");
				glm::quat turn(1.0f, 0.0f, 0.0f, 0.0f);
				if (rotation.valid())
				{
					if (!rotation.is<ScriptQuat>())
					{
						ThrowScriptError("Debug.DrawBox: rotation: expected a Quat or nil");
					}
					turn = rotation.as<ScriptQuat&>().Get();
				}
				engine->GetDebugDraw().DrawBox(
					CheckPoint(center, "Debug.DrawBox"), CheckPoint(halfExtents, "Debug.DrawBox"), turn, style.Color,
					style.Duration);
			};
			debug["DrawSphere"] =
				[engine](const ScriptVec3& center, double radius, sol::object color, sol::object duration) {
					const Style style = CheckStyle(*engine, color, duration, "Debug.DrawSphere");
					if (!(radius >= 0.0) || !std::isfinite(radius))
					{
						ThrowScriptError("Debug.DrawSphere: the radius must be zero or more");
					}
					engine->GetDebugDraw().DrawSphere(
						CheckPoint(center, "Debug.DrawSphere"), static_cast<float>(radius), style.Color,
						style.Duration);
				};
		}

		void DocumentDebug(ApiRegistry& registry)
		{
			registry.Document(
				"Log", ApiEntryKind::Table, "Log", "Messages to the engine's log, with the location of the call.",
				"Log.Warn(\"no spawn point\")");
			registry.Document(
				"Log.Info", ApiEntryKind::Function, "Log.Info(...: any)",
				"Logs the values, separated by tabs, at info level (as print does).", "Log.Info(\"score\", score)");
			registry.Document(
				"Log.Warn", ApiEntryKind::Function, "Log.Warn(...: any)", "Logs at warning level.",
				"Log.Warn(\"low health\", health)");
			registry.Document(
				"Log.Error", ApiEntryKind::Function, "Log.Error(...: any)",
				"Logs at error level. It does not stop the script (error does).", "Log.Error(\"missing item\", id)");
			registry.Document(
				"Debug", ApiEntryKind::Table, "Debug",
				"Shapes drawn over the scene for debugging. They are not part of the simulation state. A shape shows "
				"for `duration` seconds of simulated time, or until the next tick.",
				"Debug.DrawLine(from, to, Color(1, 0, 0))");
			registry.Document(
				"Debug.DrawLine", ApiEntryKind::Function,
				"Debug.DrawLine(from: Vec3, to: Vec3, color?: Color, duration?: number)", "A line segment.",
				"Debug.DrawLine(position, target, Color(1, 0, 0), 0.5)");
			registry.Document(
				"Debug.DrawBox", ApiEntryKind::Function,
				"Debug.DrawBox(center: Vec3, halfExtents: Vec3, color?: Color, duration?: number, rotation?: Quat)",
				"A wireframe box.", "Debug.DrawBox(center, Vec3(1, 1, 1))");
			registry.Document(
				"Debug.DrawSphere", ApiEntryKind::Function,
				"Debug.DrawSphere(center: Vec3, radius: number, color?: Color, duration?: number)",
				"A wireframe sphere.", "Debug.DrawSphere(position, 0.5)");
		}
	}

	namespace Bindings
	{
		void RegisterDebugApi(ApiRegistry& registry)
		{
			registry.RegisterBinder("Debug", &BindDebug);
			DocumentDebug(registry);
		}
	}
}
