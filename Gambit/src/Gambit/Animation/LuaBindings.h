#pragma once

namespace Gambit
{
	class ApiRegistry;

	// The Lua table Animation: playing clips on animators, their layers and joints, and tweens.
	void RegisterAnimationScriptApi(ApiRegistry& registry);
}
