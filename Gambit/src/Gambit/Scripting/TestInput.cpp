#include "gbpch.h"

#include "Gambit/Scripting/TestInput.h"

#include "Gambit/Input/InputState.h"

#include <cmath>

namespace Gambit
{
	namespace
	{
		constexpr float Tolerance = 1.0e-3f;

		float Sign(float value) noexcept
		{
			return value < 0.0f ? -1.0f : 1.0f;
		}

		size_t GamepadOf(const InputBinding& binding) noexcept
		{
			return binding.Gamepad < 0 ? 0 : static_cast<size_t>(binding.Gamepad);
		}
	}

	InputFrame TestInput::Sample()
	{
		const InputFrame frame = m_Held;
		m_Held.MouseDeltaX = 0;
		m_Held.MouseDeltaY = 0;
		m_Held.ScrollX = 0;
		m_Held.ScrollY = 0;
		// What was consumed must not be taken back later.
		for (auto& [action, changes] : m_Driven)
		{
			std::erase_if(changes, [](const Change& change) {
				return change.Type == Change::Kind::MouseDelta || change.Type == Change::Kind::Scroll;
			});
		}
		return frame;
	}

	Result<const InputAction*> TestInput::FindAction(std::string_view name) const
	{
		const InputActionId id = m_Actions ? m_Actions->Find(name) : InvalidInputAction;
		if (id == InvalidInputAction)
		{
			return Error::Format("there is no input action '{}'", name);
		}
		return &m_Actions->GetActions()[id];
	}

	void TestInput::Apply(InputFrame& frame, const Change& change) noexcept
	{
		switch (change.Type)
		{
			case Change::Kind::Key:
				frame.SetKey(static_cast<KeyCode>(change.Code), true);
				break;
			case Change::Kind::MouseButton:
				frame.SetMouseButton(static_cast<MouseButton>(change.Code), true);
				break;
			case Change::Kind::GamepadButton:
				frame.Gamepads[change.Gamepad].Connected = true;
				frame.Gamepads[change.Gamepad].SetButton(static_cast<GamepadButton>(change.Code), true);
				break;
			case Change::Kind::GamepadAxis:
			{
				const auto axis = static_cast<GamepadAxis>(change.Code);
				frame.Gamepads[change.Gamepad].Connected = true;
				frame.Gamepads[change.Gamepad].Axes[static_cast<size_t>(axis)] = IsGamepadTrigger(axis)
					? QuantizeGamepadTrigger(change.Value.x)
					: QuantizeGamepadAxis(change.Value.x);
				break;
			}
			case Change::Kind::MouseDelta:
				frame.MouseDeltaX += QuantizeToFixedPoint(static_cast<double>(change.Value.x));
				frame.MouseDeltaY += QuantizeToFixedPoint(static_cast<double>(change.Value.y));
				break;
			case Change::Kind::Scroll:
				frame.ScrollX += QuantizeToFixedPoint(static_cast<double>(change.Value.x));
				frame.ScrollY += QuantizeToFixedPoint(static_cast<double>(change.Value.y));
				break;
		}
	}

	void TestInput::Undo(const std::string& action) noexcept
	{
		const auto driven = m_Driven.find(action);
		if (driven == m_Driven.end())
		{
			return;
		}
		for (const Change& change : driven->second)
		{
			switch (change.Type)
			{
				case Change::Kind::Key:
					m_Held.SetKey(static_cast<KeyCode>(change.Code), false);
					break;
				case Change::Kind::MouseButton:
					m_Held.SetMouseButton(static_cast<MouseButton>(change.Code), false);
					break;
				case Change::Kind::GamepadButton:
					m_Held.Gamepads[change.Gamepad].SetButton(static_cast<GamepadButton>(change.Code), false);
					break;
				case Change::Kind::GamepadAxis:
					m_Held.Gamepads[change.Gamepad].Axes[static_cast<size_t>(change.Code)] = 0;
					break;
				case Change::Kind::MouseDelta:
					m_Held.MouseDeltaX -= QuantizeToFixedPoint(static_cast<double>(change.Value.x));
					m_Held.MouseDeltaY -= QuantizeToFixedPoint(static_cast<double>(change.Value.y));
					break;
				case Change::Kind::Scroll:
					m_Held.ScrollX -= QuantizeToFixedPoint(static_cast<double>(change.Value.x));
					m_Held.ScrollY -= QuantizeToFixedPoint(static_cast<double>(change.Value.y));
					break;
			}
		}
		m_Driven.erase(driven);
	}

	Result<void> TestInput::Drive(const InputAction& action, glm::vec2 value)
	{
		// Every way the bindings offer to reach the value; which of them does is found by evaluating it the way the
		// game will.
		std::vector<std::vector<Change>> candidates;
		const auto digital = [&](Change::Kind kind, auto code, size_t gamepad = 0) {
			candidates.push_back({ Change{ kind, static_cast<int32_t>(code), gamepad, {} } });
		};
		const bool button = action.Type == InputActionType::Button;
		float tolerance = Tolerance;
		for (const InputBinding& binding : action.Bindings)
		{
			const size_t gamepad = GamepadOf(binding);
			const float scale = binding.Scale == 0.0f ? 1.0f : binding.Scale;
			switch (binding.Type)
			{
				case InputBindingType::Key:
					digital(Change::Kind::Key, binding.Key);
					break;
				case InputBindingType::MouseButton:
					digital(Change::Kind::MouseButton, binding.Button);
					break;
				case InputBindingType::GamepadButton:
					digital(Change::Kind::GamepadButton, binding.PadButton, gamepad);
					break;
				case InputBindingType::Composite1D:
					digital(Change::Kind::Key, binding.Key);
					digital(Change::Kind::Key, binding.NegativeKey);
					break;
				case InputBindingType::Composite2D:
				{
					for (const float direction : { 1.0f, -1.0f })
					{
						std::vector<Change> keys;
						const glm::vec2 wanted = value * direction;
						const auto add = [&](KeyCode key) {
							keys.push_back(Change{ Change::Kind::Key, static_cast<int32_t>(key), 0, {} });
						};
						if (std::abs(wanted.x) > Tolerance)
						{
							add(wanted.x > 0.0f ? binding.Right : binding.Left);
						}
						if (std::abs(wanted.y) > Tolerance)
						{
							add(wanted.y > 0.0f ? binding.Up : binding.Down);
						}
						candidates.push_back(std::move(keys));
					}
					break;
				}
				case InputBindingType::GamepadAxis:
				{
					const bool trigger = IsGamepadTrigger(binding.PadAxis);
					if (button)
					{
						for (const float raw : { 1.0f, -1.0f })
						{
							candidates.push_back({ Change{ Change::Kind::GamepadAxis,
							                               static_cast<int32_t>(binding.PadAxis),
							                               gamepad,
							                               { raw, 0.0f } } });
						}
						break;
					}
					const float wanted = (binding.Invert ? -value.x : value.x) / scale;
					const float raw = Sign(wanted) * (std::abs(wanted) * (1.0f - binding.Deadzone) + binding.Deadzone);
					if (!trigger || raw >= 0.0f)
					{
						candidates.push_back({ Change{ Change::Kind::GamepadAxis,
						                               static_cast<int32_t>(binding.PadAxis),
						                               gamepad,
						                               { raw, 0.0f } } });
					}
					break;
				}
				case InputBindingType::GamepadStick:
				{
					glm::vec2 wanted = value / scale;
					wanted.x = binding.InvertX ? -wanted.x : wanted.x;
					wanted.y = binding.InvertY ? -wanted.y : wanted.y;
					const float length = std::sqrt(wanted.x * wanted.x + wanted.y * wanted.y);
					const glm::vec2 raw = wanted / length * (length * (1.0f - binding.Deadzone) + binding.Deadzone);
					const bool right = binding.Stick == GamepadStick::Right;
					candidates.push_back(
						{ Change{ Change::Kind::GamepadAxis,
					              static_cast<int32_t>(right ? GamepadAxis::RightX : GamepadAxis::LeftX),
					              gamepad,
					              { raw.x, 0.0f } },
					      Change{ Change::Kind::GamepadAxis,
					              static_cast<int32_t>(right ? GamepadAxis::RightY : GamepadAxis::LeftY),
					              gamepad,
					              { raw.y, 0.0f } } });
					break;
				}
				case InputBindingType::MouseDelta:
				case InputBindingType::Scroll:
				{
					glm::vec2 wanted = value / scale;
					if (action.Type == InputActionType::Axis1D)
					{
						const float raw = binding.Invert ? -wanted.x : wanted.x;
						wanted = binding.Axis == InputAxis::X ? glm::vec2(raw, 0.0f) : glm::vec2(0.0f, raw);
					}
					else
					{
						wanted.x = binding.InvertX ? -wanted.x : wanted.x;
						wanted.y = binding.InvertY ? -wanted.y : wanted.y;
					}
					const Change::Kind kind =
						binding.Type == InputBindingType::MouseDelta ? Change::Kind::MouseDelta : Change::Kind::Scroll;
					candidates.push_back({ Change{ kind, 0, 0, wanted } });
					tolerance = std::max(tolerance, std::abs(scale) / static_cast<float>(InputFixedPointScale));
					break;
				}
			}
		}

		for (std::vector<Change>& candidate : candidates)
		{
			InputFrame frame;
			for (const Change& change : candidate)
			{
				Apply(frame, change);
			}
			InputState state(m_Actions);
			state.Update(frame);
			const bool reached = button ? state.IsDown(action.Name)
										: std::abs(state.GetAxis2D(action.Name).x - value.x) <= tolerance
					&& std::abs(state.GetAxis2D(action.Name).y - value.y) <= tolerance;
			if (!reached)
			{
				continue;
			}
			for (const Change& change : candidate)
			{
				Apply(m_Held, change);
			}
			m_Driven[action.Name] = std::move(candidate);
			return {};
		}
		if (button)
		{
			return Error::Format("the input action '{}' has no binding that can be pressed", action.Name);
		}
		return Error::Format(
			"no binding of the input action '{}' can produce ({}, {}): keys and buttons give all or nothing",
			action.Name, value.x, value.y);
	}

	Result<void> TestInput::Press(std::string_view action)
	{
		Result<const InputAction*> found = FindAction(action);
		if (!found)
		{
			return found.GetError();
		}
		if ((*found)->Type != InputActionType::Button)
		{
			return Error::Format("the input action '{}' is an axis: use SetAxis or SetAxis2D", action);
		}
		Undo((*found)->Name);
		return Drive(**found, { 1.0f, 0.0f });
	}

	Result<void> TestInput::Release(std::string_view action)
	{
		Result<const InputAction*> found = FindAction(action);
		if (!found)
		{
			return found.GetError();
		}
		Undo((*found)->Name);
		return {};
	}

	Result<void> TestInput::SetAxis(std::string_view action, float value)
	{
		Result<const InputAction*> found = FindAction(action);
		if (!found)
		{
			return found.GetError();
		}
		if ((*found)->Type != InputActionType::Axis1D)
		{
			return Error::Format("SetAxis needs an Axis1D action, which '{}' is not", action);
		}
		Undo((*found)->Name);
		return value == 0.0f ? Result<void>() : Drive(**found, { value, 0.0f });
	}

	Result<void> TestInput::SetAxis2D(std::string_view action, glm::vec2 value)
	{
		Result<const InputAction*> found = FindAction(action);
		if (!found)
		{
			return found.GetError();
		}
		if ((*found)->Type != InputActionType::Axis2D)
		{
			return Error::Format("SetAxis2D needs an Axis2D action, which '{}' is not", action);
		}
		Undo((*found)->Name);
		return value.x == 0.0f && value.y == 0.0f ? Result<void>() : Drive(**found, value);
	}

	void TestInput::SetMousePosition(glm::vec2 position) noexcept
	{
		m_Held.MouseX = QuantizeToFixedPoint(static_cast<double>(position.x));
		m_Held.MouseY = QuantizeToFixedPoint(static_cast<double>(position.y));
	}

	void TestInput::MoveMouse(glm::vec2 delta) noexcept
	{
		const auto add = [](int32_t& value, float change) {
			value =
				QuantizeToFixedPoint(static_cast<double>(value) / InputFixedPointScale + static_cast<double>(change));
		};
		add(m_Held.MouseX, delta.x);
		add(m_Held.MouseY, delta.y);
		add(m_Held.MouseDeltaX, delta.x);
		add(m_Held.MouseDeltaY, delta.y);
	}

	void TestInput::Scroll(glm::vec2 steps) noexcept
	{
		m_Held.ScrollX = QuantizeToFixedPoint(
			static_cast<double>(m_Held.ScrollX) / InputFixedPointScale + static_cast<double>(steps.x));
		m_Held.ScrollY = QuantizeToFixedPoint(
			static_cast<double>(m_Held.ScrollY) / InputFixedPointScale + static_cast<double>(steps.y));
	}

	void TestInput::SetGamepadButton(size_t gamepad, GamepadButton button, bool down) noexcept
	{
		GB_CORE_ASSERT(gamepad < MaxGamepads, "no such gamepad");
		m_Held.Gamepads[gamepad].Connected = true;
		m_Held.Gamepads[gamepad].SetButton(button, down);
	}

	void TestInput::SetGamepadAxis(size_t gamepad, GamepadAxis axis, float value) noexcept
	{
		GB_CORE_ASSERT(gamepad < MaxGamepads, "no such gamepad");
		m_Held.Gamepads[gamepad].Connected = true;
		m_Held.Gamepads[gamepad].Axes[static_cast<size_t>(axis)] =
			IsGamepadTrigger(axis) ? QuantizeGamepadTrigger(value) : QuantizeGamepadAxis(value);
	}
}
