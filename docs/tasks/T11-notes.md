# T11 notes (running log)

Checkpoints (from the brief): (1) Lua/sol2 build + sandboxed ScriptEngine (errors, memory cap, watchdog) + tests;
(2) Component/System declarations, reference proxies, ScriptSystem + tests; (3) core API + ApiRegistry + Lua library +
tests; (4) project-open schema registration in every host, commands, docs/guide/skill, determinism test.

## Done
- Checkpoint 1: `lua::lua` / `sol2::sol2` targets (ThirdParty/CMakeLists.txt), `Gambit/Scripting/LuaUser.h` (D-060),
  `ScriptEngine` (sandbox, require through the VFS and the embedded engine library, script discovery in path order, global
  freeze, protected calls with file:line + traceback, memory cap, instruction watchdog, Evaluate), `ApiRegistry` with the
  binder list and docs, math library on DMath/world Random, Vec2/3/4, Quat, Color, Mat4 and Math bindings, `ScriptValue`
  (plain data, also the future event payload), `MemoryMount` (Core), engine Lua library `SortedPairs`, `Table`
  (`Gambit/Lua`, embedded by `cmake/GambitLuaLibrary.cmake`).

- Checkpoint 2: `Component(...)` declarations (inferred and explicit field types, fields ordered by name), `System` and
  `Test` declarations (`ScriptEngine::GetComponents/GetSystems/GetTests`), schema mode, `ScriptSystem` +
  `ScriptRuntimeSystem` (`AttachToWorld`, `ScriptEngine::Find`), `Entity` and the first part of `World` (Spawn, Destroy,
  Find, FindByUUID, Query, QueryFirst, Count, Tick, Time, DeltaTime, Random), component/struct/array proxies by
  `FieldBinding` with bound vectors, `GetOptionalArgument`. Tests: DeclarationTests, ComponentProxyTests,
  WorldBindingsTests, ScriptSystemTests.

- D-091: Lua compiled as C++ (ScriptUnwindTests.cpp).
- Checkpoint 3 (first part): `Input` + key constants, `Log`, `Debug` (renderer's DebugDrawList), `Copy()` on math
  values, `StateMachine` library module (D-061). Registry reference slots are reserved per state (replaced by D-064).
- Checkpoint 3 (second part): `World:Instantiate/LoadScene/Emit/Events` (C++ events through
  `ECS/EventReflection.h`), `Data` (ContentBindings.cpp, ContentBindingsTests.cpp); `ScriptSceneSystem`;
  `ScriptEngineSpecification::Assets`, `ScriptEngine::GetLoadedScenes`.
- Checkpoint 3 complete: proxy docs and the completeness test (ApiCompletenessTests.cpp: add new bindings' objects
  to its walk).
- Checkpoint 4 (first part, D-062): `Scripting/ScriptProject` (schema load/unload, `AttachProjectScripts`),
  `EditorContext` (`GetScriptComponents/Errors`, `CreateSimulationWorld` scripting, `CreateSimulationWorldFromFile`),
  `sim.run` scriptErrors/loadedScenes, `project.info`, CLI round-trip test.
- Checkpoint 4 (rest): docs/guides/Scripting.md, .claude/skills/add-script-api, the 600-tick determinism test;
  GCC and Clang Debug, Release and Dist checks pass; ROADMAP status `review`.

## Remaining
- Nothing: reviewed, see `T11-review.md`.
- Not covered (decide in review): a script component schema changed on disk needs the project to be reopened (D-062);
  `GambitRuntime` does not open projects yet, so it runs no scripts.

## Findings
- A separate Clang Debug dir: `CC=clang CXX=clang++ cmake --preset linux-debug -B build/Clang` (then `cmake --build`,
  run `build/Clang/bin/GambitTests` under `xvfb-run` and `ctest --test-dir build/Clang`).
- Never write `CHECK(fixture.Eval(a) == fixture.Eval(b))` where one side changes what the other reads: Clang evaluates
  the left operand first, GCC the right.
- sol2 strips the class table from `call_constructor` arguments; class tables hold only `__name`, methods and properties
  live in the instance metatable (walk `next, getmetatable(instance)`), `pairs(ClassTable)` errors (sol2 `__pairs`).
- C++ code that pushes onto a Lua stack must `lua_checkstack` (recursive conversions overflowed the 20 guaranteed slots).
- `sol::optional<sol::object>::value_or(sol::lua_nil)` yields an object without a Lua state: `get_type()` on it crashes.
  Take a plain `sol::object` parameter (an absent argument is a nil object with a state).
- `sol::optional<T>` parameters take a value of the wrong type for a missing one: use `GetOptionalArgument<T>`
  (LuaBindings.h) with a `sol::object` parameter.
- sol2's `is<int64_t>()` checks number precision only with `SOL_ALL_SAFETIES_ON` (not in Dist): binding code that must
  tell integers from floats uses `lua_isinteger` / `lua_tointegerx` itself (ComponentBindings.cpp `ToInteger`).
- Floats print NaN as `-nan` on x86: format non-finite numbers by hand in messages (`DescribeNonFinite`).
- With C++ Lua, raising through a `noexcept` function ends the process: never bind a `noexcept` function, and never
  call Lua API that can raise from one. sol2 has a few `noexcept` paths of its own (reference copies, nested pushes);
  the memory-limit sweep test (suite `slow`) exercises the bindings for that: extend it with new kinds of bindings.
- A C++ exception thrown through a `noexcept` frame of sol2 ends the process: `luaL_ref` inside its reference
  constructors was one, and the message of its type errors another. Such calls are exempt from the memory cap by a macro
  in `LuaUser.h` (D-064). If the sweep test aborts again, look for the next such path.
- `Gambit/Renderer/DebugDraw.h` already has `DebugDrawList`: do not define engine types without searching for them.
