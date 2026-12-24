#pragma once

#include <cstdint>

struct lua_State;

namespace Gambit
{
	class ApiRegistry;
	class ScriptEngine;

	// The Audio table and the AudioSound type of the script API (T16). Register after the entity API.
	void RegisterAudioScriptApi(ApiRegistry& registry);

	// Pushes an AudioSound handle as scripts hold it, for checks of the API that have no clip to play.
	void PushAudioSound(lua_State* state, ScriptEngine& engine, uint32_t id);
}
