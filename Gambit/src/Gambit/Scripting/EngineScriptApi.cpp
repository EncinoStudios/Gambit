#include "gbpch.h"

#include "Gambit/Animation/LuaBindings.h"
#include "Gambit/Audio/LuaBindings.h"
#include "Gambit/Physics/LuaBindings.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/Bindings/CoreBindings.h"
#include "Gambit/Scripting/Bindings/TestContext.h"

namespace Gambit
{
	// The one place that knows every module with a Lua API (D-041), like RegisterEngineTypes for reflection: each
	// module contributes one registration function, called here in a fixed order. Binders run in this order, so the
	// core math types come first.
	void RegisterEngineScriptApi(ApiRegistry& registry)
	{
		Bindings::RegisterSandboxApi(registry);
		Bindings::RegisterMathApi(registry);
		Bindings::RegisterDeclarationApi(registry);
		Bindings::RegisterComponentApi(registry);
		Bindings::RegisterEntityApi(registry);
		Bindings::RegisterWorldApi(registry);
		Bindings::RegisterContentApi(registry);
		Bindings::RegisterInputApi(registry);
		Bindings::RegisterDebugApi(registry);
		RegisterPhysicsScriptApi(registry);
		RegisterAnimationScriptApi(registry);
		RegisterAudioScriptApi(registry);
		Bindings::RegisterLibraryApi(registry);
		Bindings::RegisterTestApi(registry);
	}
}
