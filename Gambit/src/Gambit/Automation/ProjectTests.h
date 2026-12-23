#pragma once

#include "Gambit/Scripting/LuaTestRunner.h"

namespace Gambit
{
	class EditorContext;

	// The test runner of the open project of `context` (there must be one), whose test worlds start like every other
	// simulation of the host (EditorContext::CreateSimulationWorld). The context must outlive the runner.
	[[nodiscard]] LuaTestRunnerSpecification MakeLuaTestSpecification(EditorContext& context);
}
