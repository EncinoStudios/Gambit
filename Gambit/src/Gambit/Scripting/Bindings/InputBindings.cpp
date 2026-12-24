#include "gbpch.h"

#include "Gambit/Core/ClosestNames.h"
#include "Gambit/Input/InputState.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/Bindings/BindingSupport.h"
#include "Gambit/Scripting/Bindings/CoreBindings.h"
#include "Gambit/Scripting/Bindings/InputArguments.h"
#include "Gambit/Scripting/Bindings/MissingMembers.h"

// Input (D-012, D-041): Lua reads the InputFrame of the current tick through the engine's InputState, never a device,
// so recorded input replays the same way. Action names come from the project's input mapping; a name it does not have
// is an error, so that a typo does not read as a key that is never pressed.

namespace Gambit
{
	namespace
	{
		using Bindings::CheckCode;
		using Bindings::CheckGamepads;
		using Bindings::CheckKey;
		using Bindings::CheckMouseButton;

		InputActionId FindAction(ScriptEngine& engine, std::string_view name)
		{
			const InputActionId id = engine.GetInput().Find(name);
			if (id == InvalidInputAction)
			{
				ThrowScriptError("Input: there is no input action '{}'", name);
			}
			return id;
		}

		bool IsPadButtonDown(const InputFrame& frame, GamepadButton button, std::pair<size_t, size_t> pads)
		{
			for (size_t pad = pads.first; pad < pads.second; ++pad)
			{
				if (frame.Gamepads[pad].IsButtonDown(button))
				{
					return true;
				}
			}
			return false;
		}

		ScriptVec2 FromFixedPoint(int32_t x, int32_t y)
		{
			constexpr float Scale = 1.0f / static_cast<float>(InputFixedPointScale);
			return ScriptVec2{ glm::vec2(static_cast<float>(x) * Scale, static_cast<float>(y) * Scale) };
		}

		// The work of looking for a close name (CountScriptWork).
		constexpr uint64_t UnknownNameWork = 3000;

		// A table of named constants that cannot be changed and raises for a name it does not have.
		template<typename E>
		void BindConstants(ScriptBindingContext& context, const char* name, int64_t first, E count)
		{
			sol::state_view& lua = context.GetLua();
			sol::table values = lua.create_table();
			for (int64_t code = first; code < static_cast<int64_t>(count); ++code)
			{
				values[std::string(ToString(static_cast<E>(code)))] = code;
			}
			sol::table metatable = lua.create_table();
			metatable[sol::meta_function::index] = [engine = &context.GetEngine(), name, values, first,
			                                        count](const sol::table&, sol::stack_object key) {
				const sol::object value = values.raw_get<sol::object>(key);
				if (!value.valid())
				{
					if (key.get_type() != sol::type::string)
					{
						ThrowScriptError("{}: its constants are named by strings", name);
					}
					CountScriptWork(*engine, UnknownNameWork);
					std::vector<std::string> names;
					for (int64_t code = first; code < static_cast<int64_t>(count); ++code)
					{
						names.emplace_back(ToString(static_cast<E>(code)));
					}
					const std::string text = Bindings::ShortenKey(key.as<std::string_view>());
					const std::vector<std::string> close = FindClosestNames(text, names, 1);
					ThrowScriptError(
						"{} has no constant '{}'{}", name, text,
						close.empty() ? std::string() : std::format(" (did you mean '{}'?)", close.front()));
				}
				return value;
			};
			metatable[sol::meta_function::new_index] = [name](const sol::table&, sol::stack_object, sol::stack_object) {
				ThrowScriptError("{} is a table of constants and cannot be changed", name);
			};
			metatable["__metatable"] = false;
			sol::table proxy = lua.create_table();
			proxy[sol::metatable_key] = metatable;
			context.GetGlobals()[name] = proxy;
		}

		// The same table for the editor stubs and the reference.
		template<typename E>
		std::vector<std::pair<std::string, int64_t>> ConstantValues(int first)
		{
			std::vector<std::pair<std::string, int64_t>> values;
			for (int code = first; code < static_cast<int>(E::Count); ++code)
			{
				values.emplace_back(ToString(static_cast<E>(code)), code);
			}
			return values;
		}

		void BindInput(ScriptBindingContext& context)
		{
			ScriptEngine* engine = &context.GetEngine();
			BindConstants(context, "Key", 1, KeyCode::Count);
			BindConstants(context, "MouseButton", 0, MouseButton::Count);
			BindConstants(context, "GamepadButton", 0, GamepadButton::Count);
			BindConstants(context, "GamepadAxis", 0, GamepadAxis::Count);

			sol::table input = context.GetLua().create_table();
			context.GetGlobals()["Input"] = input;

			input["IsDown"] = [engine](std::string_view action) {
				return engine->GetInput().IsDown(FindAction(*engine, action));
			};
			input["WasPressed"] = [engine](std::string_view action) {
				return engine->GetInput().WasPressed(FindAction(*engine, action));
			};
			input["WasReleased"] = [engine](std::string_view action) {
				return engine->GetInput().WasReleased(FindAction(*engine, action));
			};
			input["GetAxis"] = [engine](std::string_view action) {
				return static_cast<double>(engine->GetInput().GetAxis(FindAction(*engine, action)));
			};
			input["GetAxis2D"] = [engine](std::string_view action) {
				return ScriptVec2{ engine->GetInput().GetAxis2D(FindAction(*engine, action)) };
			};

			input["IsKeyDown"] = [engine](sol::object key) {
				return engine->GetInput().GetFrame().IsKeyDown(CheckKey(key, "Input.IsKeyDown"));
			};
			input["WasKeyPressed"] = [engine](sol::object key) {
				const KeyCode code = CheckKey(key, "Input.WasKeyPressed");
				const InputState& state = engine->GetInput();
				return state.GetFrame().IsKeyDown(code) && !state.GetPreviousFrame().IsKeyDown(code);
			};
			input["WasKeyReleased"] = [engine](sol::object key) {
				const KeyCode code = CheckKey(key, "Input.WasKeyReleased");
				const InputState& state = engine->GetInput();
				return !state.GetFrame().IsKeyDown(code) && state.GetPreviousFrame().IsKeyDown(code);
			};

			input["IsMouseDown"] = [engine](sol::object button) {
				return engine->GetInput().GetFrame().IsMouseButtonDown(CheckMouseButton(button, "Input.IsMouseDown"));
			};
			input["WasMousePressed"] = [engine](sol::object button) {
				const MouseButton code = CheckMouseButton(button, "Input.WasMousePressed");
				const InputState& state = engine->GetInput();
				return state.GetFrame().IsMouseButtonDown(code) && !state.GetPreviousFrame().IsMouseButtonDown(code);
			};
			input["WasMouseReleased"] = [engine](sol::object button) {
				const MouseButton code = CheckMouseButton(button, "Input.WasMouseReleased");
				const InputState& state = engine->GetInput();
				return !state.GetFrame().IsMouseButtonDown(code) && state.GetPreviousFrame().IsMouseButtonDown(code);
			};
			input["MousePosition"] = [engine]() {
				const InputFrame& frame = engine->GetInput().GetFrame();
				return FromFixedPoint(frame.MouseX, frame.MouseY);
			};
			input["MouseDelta"] = [engine]() {
				const InputFrame& frame = engine->GetInput().GetFrame();
				return FromFixedPoint(frame.MouseDeltaX, frame.MouseDeltaY);
			};
			input["Scroll"] = [engine]() {
				const InputFrame& frame = engine->GetInput().GetFrame();
				return FromFixedPoint(frame.ScrollX, frame.ScrollY);
			};

			input["IsGamepadConnected"] = [engine](sol::object gamepad) {
				const auto [first, last] = CheckGamepads(gamepad, "Input.IsGamepadConnected");
				const InputFrame& frame = engine->GetInput().GetFrame();
				return std::any_of(
					frame.Gamepads.begin() + first, frame.Gamepads.begin() + last,
					[](const GamepadFrame& pad) { return pad.Connected; });
			};
			input["IsGamepadButtonDown"] = [engine](sol::object button, sol::object gamepad) {
				const GamepadButton code =
					CheckCode(button, "Input.IsGamepadButtonDown", "GamepadButton", 0, GamepadButton::Count);
				return IsPadButtonDown(
					engine->GetInput().GetFrame(), code, CheckGamepads(gamepad, "Input.IsGamepadButtonDown"));
			};
			input["WasGamepadButtonPressed"] = [engine](sol::object button, sol::object gamepad) {
				const GamepadButton code =
					CheckCode(button, "Input.WasGamepadButtonPressed", "GamepadButton", 0, GamepadButton::Count);
				const auto pads = CheckGamepads(gamepad, "Input.WasGamepadButtonPressed");
				const InputState& state = engine->GetInput();
				return IsPadButtonDown(state.GetFrame(), code, pads)
					&& !IsPadButtonDown(state.GetPreviousFrame(), code, pads);
			};
			input["WasGamepadButtonReleased"] = [engine](sol::object button, sol::object gamepad) {
				const GamepadButton code =
					CheckCode(button, "Input.WasGamepadButtonReleased", "GamepadButton", 0, GamepadButton::Count);
				const auto pads = CheckGamepads(gamepad, "Input.WasGamepadButtonReleased");
				const InputState& state = engine->GetInput();
				return !IsPadButtonDown(state.GetFrame(), code, pads)
					&& IsPadButtonDown(state.GetPreviousFrame(), code, pads);
			};
			// The raw axis (no dead zone: actions have those). Of several gamepads the largest magnitude counts.
			input["GamepadAxis"] = [engine](sol::object axis, sol::object gamepad) {
				const GamepadAxis code = CheckCode(axis, "Input.GamepadAxis", "GamepadAxis", 0, GamepadAxis::Count);
				const auto [first, last] = CheckGamepads(gamepad, "Input.GamepadAxis");
				float value = 0.0f;
				for (size_t pad = first; pad < last; ++pad)
				{
					const float read = engine->GetInput().GetFrame().Gamepads[pad].GetAxis(code);
					if (std::abs(read) > std::abs(value))
					{
						value = read;
					}
				}
				return static_cast<double>(value);
			};
		}

		void DocumentInput(ApiRegistry& registry)
		{
			const auto function = [&](std::string_view name, std::string_view signature, std::string_view description,
			                          std::string_view example) {
				registry.Document(name, ApiEntryKind::Function, signature, description, example);
			};
			registry.Document(
				"Input", ApiEntryKind::Table, "Input",
				"The input of the current simulation tick: the project's actions (InputActions.json) and the raw "
				"keyboard, mouse and gamepads. An unknown action or constant is an error.",
				"if Input.WasPressed(\"Jump\") then ... end");
			function(
				"Input.IsDown", "Input.IsDown(action: string) -> boolean", "Whether the action is held.",
				"if Input.IsDown(\"Fire\") then ... end");
			function(
				"Input.WasPressed", "Input.WasPressed(action: string) -> boolean",
				"Whether the action went down on this tick.", "if Input.WasPressed(\"Jump\") then ... end");
			function(
				"Input.WasReleased", "Input.WasReleased(action: string) -> boolean",
				"Whether the action went up on this tick.", "if Input.WasReleased(\"Fire\") then ... end");
			function(
				"Input.GetAxis", "Input.GetAxis(action: string) -> number",
				"The value of a one-axis action (a button reads 1 or 0, a 2D action its length).",
				"local throttle = Input.GetAxis(\"Throttle\")");
			function(
				"Input.GetAxis2D", "Input.GetAxis2D(action: string) -> Vec2", "The value of a 2D action.",
				"local move = Input.GetAxis2D(\"Move\")");
			function(
				"Input.IsKeyDown", "Input.IsKeyDown(key: Key) -> boolean", "Whether the key is held.",
				"if Input.IsKeyDown(Key.Space) then ... end");
			function(
				"Input.WasKeyPressed", "Input.WasKeyPressed(key: Key) -> boolean",
				"Whether the key went down on this tick.", "if Input.WasKeyPressed(Key.Escape) then ... end");
			function(
				"Input.WasKeyReleased", "Input.WasKeyReleased(key: Key) -> boolean",
				"Whether the key went up on this tick.", "if Input.WasKeyReleased(Key.E) then ... end");
			function(
				"Input.IsMouseDown", "Input.IsMouseDown(button: MouseButton) -> boolean",
				"Whether the mouse button is held.", "if Input.IsMouseDown(MouseButton.Left) then ... end");
			function(
				"Input.WasMousePressed", "Input.WasMousePressed(button: MouseButton) -> boolean",
				"Whether the mouse button went down on this tick.",
				"if Input.WasMousePressed(MouseButton.Right) then ... end");
			function(
				"Input.WasMouseReleased", "Input.WasMouseReleased(button: MouseButton) -> boolean",
				"Whether the mouse button went up on this tick.",
				"if Input.WasMouseReleased(MouseButton.Left) then ... end");
			function(
				"Input.MousePosition", "Input.MousePosition() -> Vec2", "The mouse position in window pixels.",
				"local cursor = Input.MousePosition()");
			function(
				"Input.MouseDelta", "Input.MouseDelta() -> Vec2", "The mouse movement of this tick in pixels.",
				"yaw = yaw - Input.MouseDelta().x * sensitivity");
			function(
				"Input.Scroll", "Input.Scroll() -> Vec2", "The scroll wheel movement of this tick in steps.",
				"zoom = zoom + Input.Scroll().y");
			function(
				"Input.IsGamepadConnected", "Input.IsGamepadConnected(gamepad?: integer) -> boolean",
				"Whether the gamepad (1 to 4), or any when nil, is connected.",
				"if Input.IsGamepadConnected() then ... end");
			function(
				"Input.IsGamepadButtonDown",
				"Input.IsGamepadButtonDown(button: GamepadButton, gamepad?: integer) -> boolean",
				"Whether the button is held on the gamepad (any when nil).",
				"if Input.IsGamepadButtonDown(GamepadButton.A) then ... end");
			function(
				"Input.WasGamepadButtonPressed",
				"Input.WasGamepadButtonPressed(button: GamepadButton, gamepad?: integer) -> boolean",
				"Whether the button went down on this tick.",
				"if Input.WasGamepadButtonPressed(GamepadButton.Start, 1) then ... end");
			function(
				"Input.WasGamepadButtonReleased",
				"Input.WasGamepadButtonReleased(button: GamepadButton, gamepad?: integer) -> boolean",
				"Whether the button went up on this tick.",
				"if Input.WasGamepadButtonReleased(GamepadButton.X) then ... end");
			function(
				"Input.GamepadAxis", "Input.GamepadAxis(axis: GamepadAxis, gamepad?: integer) -> number",
				"The raw axis in [-1, 1] (triggers [0, 1]), without dead zone; of any gamepad when nil, the one "
				"pushed furthest.",
				"local x = Input.GamepadAxis(GamepadAxis.LeftX)");
			registry
				.Document(
					"Key", ApiEntryKind::Constant, "Key",
					"The keyboard keys, by the names InputActions.json uses: Key.Space, Key.A, Key.LeftShift, Key.Up, "
					"...",
					"Input.IsKeyDown(Key.W)")
				.Values = ConstantValues<KeyCode>(1);
			registry
				.Document(
					"MouseButton", ApiEntryKind::Constant, "MouseButton",
					"The mouse buttons: Left, Right, Middle, Button4 to Button8.",
					"Input.IsMouseDown(MouseButton.Middle)")
				.Values = ConstantValues<MouseButton>(0);
			registry
				.Document(
					"GamepadButton", ApiEntryKind::Constant, "GamepadButton",
					"The gamepad buttons: A, B, X, Y, LeftBumper, RightBumper, Back, Start, Guide, LeftThumb, "
					"RightThumb, "
					"DpadUp, DpadRight, DpadDown, DpadLeft.",
					"Input.IsGamepadButtonDown(GamepadButton.B)")
				.Values = ConstantValues<GamepadButton>(0);
			registry
				.Document(
					"GamepadAxis", ApiEntryKind::Constant, "GamepadAxis",
					"The gamepad axes: LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger.",
					"Input.GamepadAxis(GamepadAxis.RightTrigger)")
				.Values = ConstantValues<GamepadAxis>(0);
		}
	}

	namespace Bindings
	{
		void RegisterInputApi(ApiRegistry& registry)
		{
			registry.RegisterBinder("Input", &BindInput);
			DocumentInput(registry);
		}
	}
}
