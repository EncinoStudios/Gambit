#pragma once

#include "Gambit/Core/Base.h"

namespace Gambit
{
	// Jolt's process-wide state (allocator, factory, registered types, trace and assert hooks) has one owner: it exists
	// while somebody holds the handle. Shapes and systems must be destroyed before the last handle goes.
	class JoltRuntime
	{
	public:
		~JoltRuntime();
		JoltRuntime(const JoltRuntime&) = delete;
		JoltRuntime& operator=(const JoltRuntime&) = delete;

		// Thread safe.
		[[nodiscard]] static Ref<JoltRuntime> Acquire();
		// How often a Jolt assert has failed (Debug builds): a bug in the engine, never in content.
		[[nodiscard]] static uint32_t GetAssertCount() noexcept;

	private:
		JoltRuntime();
	};
}
