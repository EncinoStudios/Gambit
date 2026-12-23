#include "gbpch.h"

#include "Gambit/Physics/Internal/JoltRuntime.h"

#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/RegisterTypes.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace Gambit
{
	namespace
	{
		std::mutex s_Mutex;
		std::atomic<uint32_t> s_AssertCount{ 0 };

		void TraceToLog(const char* format, ...)
		{
			char message[1024];
			va_list arguments;
			va_start(arguments, format);
			std::vsnprintf(message, sizeof(message), format, arguments);
			va_end(arguments);
			GB_CORE_INFO("Jolt: {}", message);
		}

#ifdef JPH_ENABLE_ASSERTS
		// Reported and counted, not trapped: bad content must never end the process. The tests require the count to
		// stay zero (PhysicsWorld::GetAssertCount).
		bool AssertToLog(const char* expression, const char* message, const char* file, JPH::uint line)
		{
			++s_AssertCount;
			GB_CORE_CRITICAL(
				"Jolt assert failed: {} {} ({}:{})", expression, message != nullptr ? message : "", file, line);
			return false;
		}
#endif
	}

	Ref<JoltRuntime> JoltRuntime::Acquire()
	{
		static std::weak_ptr<JoltRuntime> s_Instance;
		const std::scoped_lock lock(s_Mutex);
		Ref<JoltRuntime> runtime = s_Instance.lock();
		if (runtime == nullptr)
		{
			// The constructor is private.
			runtime = Ref<JoltRuntime>(new JoltRuntime(), [](JoltRuntime* released) {
				const std::scoped_lock release(s_Mutex);
				delete released;
			});
			s_Instance = runtime;
		}
		return runtime;
	}

	uint32_t JoltRuntime::GetAssertCount() noexcept
	{
		return s_AssertCount.load();
	}

	// Called with s_Mutex held. A new instance can be made while the last one is still on its way out, so registration
	// is counted rather than tied to one object.
	static int s_Users = 0;

	JoltRuntime::JoltRuntime()
	{
		if (s_Users++ > 0)
		{
			return;
		}
		JPH::RegisterDefaultAllocator();
		JPH::Trace = TraceToLog;
		JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = AssertToLog;)
		JPH::Factory::sInstance = new JPH::Factory();
		JPH::RegisterTypes();
	}

	JoltRuntime::~JoltRuntime()
	{
		if (--s_Users > 0)
		{
			return;
		}
		JPH::UnregisterTypes();
		delete JPH::Factory::sInstance;
		JPH::Factory::sInstance = nullptr;
	}
}
