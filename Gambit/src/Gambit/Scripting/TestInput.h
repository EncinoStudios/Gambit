#pragma once

#include "Gambit/Core/Base.h"
#include "Gambit/Core/Result.h"
#include "Gambit/Input/InputActions.h"
#include "Gambit/Input/InputSource.h"
#include "Gambit/Math/Math.h"

#include <string>
#include <string_view>
#include <vector>

namespace Gambit
{
	// The input of a Lua test (D-041): a test says which actions, keys and axes are held, and every tick gets an
	// InputFrame of that, so that the simulation reads it exactly like the input of a player. Actions are driven
	// through their bindings, and hold their value until it is changed, whatever else is pressed or released on the
	// same device. So do keys, buttons and gamepad axes; MoveMouse and Scroll belong to the next tick only.
	class TestInput final : public InputSource
	{
	public:
		// `actions` may be null: the project has no input mapping.
		explicit TestInput(Ref<const InputActions> actions) noexcept
			: m_Actions(std::move(actions))
		{}

		[[nodiscard]] InputFrame Sample() override;

		// A Button action goes down, or up.
		[[nodiscard]] Result<void> Press(std::string_view action);
		[[nodiscard]] Result<void> Release(std::string_view action);
		// The value of an Axis1D or Axis2D action; zero releases it. Fails when no binding of the action can produce
		// the value (a key gives all or nothing).
		[[nodiscard]] Result<void> SetAxis(std::string_view action, float value);
		[[nodiscard]] Result<void> SetAxis2D(std::string_view action, glm::vec2 value);

		void SetKey(KeyCode key, bool down) noexcept { m_Held.SetKey(key, down); }
		void SetMouseButton(MouseButton button, bool down) noexcept { m_Held.SetMouseButton(button, down); }
		void SetMousePosition(glm::vec2 position) noexcept;
		// Moves the mouse: the position changes and the next tick sees the movement.
		void MoveMouse(glm::vec2 delta) noexcept;
		void Scroll(glm::vec2 steps) noexcept;
		// `gamepad` is below MaxGamepads; using one connects it.
		void SetGamepadButton(size_t gamepad, GamepadButton button, bool down) noexcept;
		void SetGamepadAxis(size_t gamepad, GamepadAxis axis, float value) noexcept;

	private:
		// One physical input that drives an action.
		struct Change
		{
			enum class Kind : uint8_t
			{
				Key,
				MouseButton,
				GamepadButton,
				GamepadAxis,
				MouseDelta,
				Scroll
			};

			Kind Type = Kind::Key;
			int32_t Code = 0; // the key, button or axis
			size_t Gamepad = 0;
			glm::vec2 Value{ 0.0f }; // of an axis (x), the mouse movement or the scrolling
		};

		// An action that is held, and the physical inputs that hold it.
		struct DrivenAction
		{
			std::string Name;
			std::vector<Change> Changes;
		};

		[[nodiscard]] Result<const InputAction*> FindAction(std::string_view name) const;
		// Holds the action with the first of its bindings with which it reads `value`; a failure changes nothing.
		[[nodiscard]] Result<void> Drive(const InputAction& action, glm::vec2 value);
		static void Apply(InputFrame& frame, const Change& change) noexcept;
		void StopDriving(std::string_view action) noexcept;

		Ref<const InputActions> m_Actions;
		InputFrame m_Held;                  // without the driven actions, which every sample adds
		std::vector<DrivenAction> m_Driven; // in the order they were driven
	};
}
