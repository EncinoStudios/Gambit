#include <doctest/doctest.h>

#include "Gambit/Input/InputActions.h"
#include "Gambit/Input/InputState.h"
#include "Gambit/Scripting/TestInput.h"

#include <string>
#include <vector>

// The input that tests simulate (D-095): an action is driven through one of its bindings, so that the game reads it
// exactly like the input of a player.

using namespace Gambit;

namespace
{
	InputActions MakeActions()
	{
		InputBinding wasd;
		wasd.Type = InputBindingType::Composite2D;
		wasd.Up = KeyCode::W;
		wasd.Down = KeyCode::S;
		wasd.Left = KeyCode::A;
		wasd.Right = KeyCode::D;
		InputBinding space;
		space.Type = InputBindingType::Key;
		space.Key = KeyCode::Space;
		InputBinding throttle;
		throttle.Type = InputBindingType::Composite1D;
		throttle.NegativeKey = KeyCode::Q;
		throttle.Key = KeyCode::E;
		InputBinding unbound = space;
		unbound.Key = KeyCode::Escape;

		std::vector<InputAction> actions;
		actions.push_back({ "Move", InputActionType::Axis2D, { wasd } });
		actions.push_back({ "Jump", InputActionType::Button, { space } });
		actions.push_back({ "Throttle", InputActionType::Axis1D, { throttle } });
		actions.push_back({ "Menu", InputActionType::Button, { unbound } });
		Result<InputActions> created = InputActions::Create(std::move(actions));
		REQUIRE_MESSAGE(created.HasValue(), (created ? "" : created.GetError().Message));
		return std::move(*created);
	}

	std::string Message(const Result<void>& result)
	{
		return result ? std::string() : result.GetError().Message;
	}
}

TEST_CASE("Scripting: test input drives actions through their bindings")
{
	const InputActions actions = MakeActions();
	TestInput input(CreateRef<const InputActions>(actions));
	InputState state(CreateRef<const InputActions>(actions));
	const InputActionId jump = actions.Find("Jump");
	const InputActionId move = actions.Find("Move");
	const InputActionId throttle = actions.Find("Throttle");

	CHECK(input.Press("Jump").HasValue());
	CHECK(input.SetAxis2D("Move", { 1.0f, 0.0f }).HasValue());
	CHECK(input.SetAxis("Throttle", -1.0f).HasValue());
	state.Update(input.Sample());
	CHECK(state.IsDown(jump));
	CHECK(state.GetAxis2D(move).x == 1.0f);
	CHECK(state.GetAxis(throttle) == -1.0f);

	CHECK(input.Release("Jump").HasValue());
	CHECK(input.SetAxis2D("Move", { 0.0f, 0.0f }).HasValue());
	CHECK(input.SetAxis("Throttle", 0.0f).HasValue());
	state.Update(input.Sample());
	CHECK_FALSE(state.IsDown(jump));
	CHECK(state.GetAxis2D(move).x == 0.0f);
	CHECK(state.GetAxis(throttle) == 0.0f);
}

TEST_CASE("Scripting: test input says why an action cannot be driven")
{
	const InputActions actions = MakeActions();
	TestInput input(CreateRef<const InputActions>(actions));
	CHECK(Message(input.Press("Fly")).find("no input action 'Fly'") != std::string::npos);
	CHECK(Message(input.Press("Move")).find("is an axis") != std::string::npos);
	CHECK_FALSE(input.SetAxis("Jump", 1.0f).HasValue());
	CHECK_FALSE(input.SetAxis2D("Throttle", { 1.0f, 0.0f }).HasValue());
	CHECK(Message(input.SetAxis2D("Move", { 0.3f, 0.0f })).find("no binding") != std::string::npos);
	CHECK(Message(input.SetAxis("Throttle", 0.5f)).find("no binding") != std::string::npos);
}
