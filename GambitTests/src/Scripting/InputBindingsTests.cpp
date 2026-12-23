#include <doctest/doctest.h>

#include "Scripting/ScriptTestSupport.h"

#include "Gambit/Input/InputActions.h"
#include "Gambit/Input/InputSource.h"

#include <utility>
#include <vector>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// The frames of a test, one per tick.
	class ScriptedInput final : public InputSource
	{
	public:
		std::vector<InputFrame> Frames;

		[[nodiscard]] InputFrame Sample() override { return m_Next < Frames.size() ? Frames[m_Next++] : InputFrame{}; }

	private:
		size_t m_Next = 0;
	};

	Ref<const InputActions> MakeActions()
	{
		InputBinding space;
		space.Key = KeyCode::Space;
		InputBinding move;
		move.Type = InputBindingType::Composite2D;
		move.Up = KeyCode::W;
		move.Down = KeyCode::S;
		move.Left = KeyCode::A;
		move.Right = KeyCode::D;
		Result<InputActions> actions =
			InputActions::Create({ InputAction{ "Jump", InputActionType::Button, { space } },
		                           InputAction{ "Move", InputActionType::Axis2D, { move } } });
		REQUIRE(actions.HasValue());
		return CreateRef<const InputActions>(std::move(*actions));
	}

	struct InputScriptFixture : ScriptFixture
	{
		ScriptedInput Source;

		InputScriptFixture()
		{
			ScriptEngineSpecification specification = MakeSpecification();
			specification.Actions = MakeActions();
			ScriptEngine& engine = Create(std::move(specification));
			engine.FinishLoading();
			REQUIRE(engine.AttachToWorld().HasValue());
			engine.SetInputSource(&Source);
		}
	};
}

TEST_CASE("Scripting: Input reads actions, keys, mouse and gamepads of the current tick")
{
	InputScriptFixture fixture;
	InputFrame frame;
	frame.SetKey(KeyCode::Space, true);
	frame.SetKey(KeyCode::D, true);
	frame.SetMouseButton(MouseButton::Right, true);
	frame.MouseX = 10 * InputFixedPointScale;
	frame.MouseY = 20 * InputFixedPointScale;
	frame.MouseDeltaX = -InputFixedPointScale / 2;
	frame.ScrollY = 2 * InputFixedPointScale;
	frame.Gamepads[1].Connected = true;
	frame.Gamepads[1].SetButton(GamepadButton::A, true);
	frame.Gamepads[1].Axes[static_cast<size_t>(GamepadAxis::LeftX)] = -GamepadAxisMaximum;
	fixture.Source.Frames = { frame, frame, InputFrame{} };

	fixture.Tick();
	CHECK(
		fixture.Eval("return { Input.IsDown('Jump'), Input.WasPressed('Jump'), Input.WasReleased('Jump') }")
		== fixture.Eval("return { true, true, false }"));
	CHECK(fixture.Eval("return Input.GetAxis('Jump')") == ScriptValue(1.0));
	CHECK(fixture.Eval("return Input.GetAxis2D('Move')") == ScriptValue(glm::vec2(1.0f, 0.0f)));
	CHECK(
		fixture.Eval("return { Input.IsKeyDown(Key.Space), Input.WasKeyPressed(Key.D), Input.IsKeyDown(Key.A), "
	                 "Input.IsMouseDown(MouseButton.Right), Input.WasMousePressed(MouseButton.Right), "
	                 "Input.IsMouseDown(MouseButton.Left) }")
		== fixture.Eval("return { true, true, false, true, true, false }"));
	CHECK(fixture.Eval("return Input.MousePosition()") == ScriptValue(glm::vec2(10.0f, 20.0f)));
	CHECK(fixture.Eval("return Input.MouseDelta()") == ScriptValue(glm::vec2(-0.5f, 0.0f)));
	CHECK(fixture.Eval("return Input.Scroll()") == ScriptValue(glm::vec2(0.0f, 2.0f)));
	CHECK(
		fixture.Eval("return { Input.IsGamepadConnected(), Input.IsGamepadConnected(1), Input.IsGamepadConnected(2), "
	                 "Input.IsGamepadButtonDown(GamepadButton.A), Input.IsGamepadButtonDown(GamepadButton.A, 1), "
	                 "Input.WasGamepadButtonPressed(GamepadButton.A, 2) }")
		== fixture.Eval("return { true, false, true, true, false, true }"));
	CHECK(fixture.Eval("return Input.GamepadAxis(GamepadAxis.LeftX)") == ScriptValue(-1.0));

	// The second tick: held, no longer pressed.
	fixture.Tick();
	CHECK(
		fixture.Eval("return { Input.IsDown('Jump'), Input.WasPressed('Jump'), Input.WasKeyPressed(Key.D) }")
		== fixture.Eval("return { true, false, false }"));
	// The third: released.
	fixture.Tick();
	CHECK(
		fixture.Eval("return { Input.IsDown('Jump'), Input.WasReleased('Jump'), Input.WasKeyReleased(Key.D), "
	                 "Input.WasMouseReleased(MouseButton.Right), Input.WasGamepadButtonReleased(GamepadButton.A) }")
		== fixture.Eval("return { false, true, true, true, true }"));
}

TEST_CASE("Scripting: Input refuses unknown actions, constants and changes to the constants")
{
	InputScriptFixture fixture;
	CHECK(Contains(fixture.EvalError("return Input.IsDown('Jmp')"), "there is no input action 'Jmp'"));
	CHECK(Contains(fixture.EvalError("return Key.Spcae"), "(evaluate):1: Key has no constant 'Spcae'"));
	CHECK(Contains(fixture.EvalError("Key.Space = 3"), "Key is a table of constants"));
	CHECK(Contains(fixture.EvalError("return Input.IsKeyDown(0)"), "expected a Key constant"));
	CHECK(Contains(fixture.EvalError("return Input.IsKeyDown('Space')"), "must be a Key constant (Key.<name>)"));
	CHECK(Contains(fixture.EvalError("return Input.IsMouseDown(99)"), "expected a MouseButton constant"));
	CHECK(Contains(fixture.EvalError("return Input.IsGamepadConnected(5)"), "a gamepad is a number from 1 to 4"));
}
