---
name: add-script-api
description: Add or change a function, type, constant or event of Gambit's Lua scripting API (bindings, ApiRegistry documentation, tests). Use whenever a module (physics, audio, animation, UI, particles, ...) gets something scripts can call or read, adds a world event, or changes the behaviour of an existing Lua function.
---

# Add to the Lua API

Background: `docs/guides/Scripting.md`, D-041, D-060 to D-062, D-064, D-091, D-129, D-133.

## 1. Bind it

- A module has its own file (`<Module>/LuaBindings.cpp` or `Scripting/Bindings/<Name>Bindings.cpp`) that includes
  `Gambit/Scripting/LuaBindings.h`, the only header that includes sol2 (it compiles slowly: keep it out of headers).
- Export one `Register<Module>ScriptApi(ApiRegistry&)` that calls `registry.RegisterBinder(name, fn)` and documents
  every name; call it from `RegisterEngineScriptApi` (`Scripting/EngineScriptApi.cpp`), after what it depends on.
- The binder runs once per Lua state: capture the `ScriptEngine*`, never a `World` or entity pointer.
- Make types with `context.NewType<T>(name, ...)`, not with sol2's `new_usertype`. After the binders have run, the engine
  replaces every documented function and method by one that refuses more arguments than the signature has (D-129): a binder that
  compares or keeps its functions does so in `context.WhenBound`. A constructor (`sol::call_constructor`) counts its own.
- Wrong-type and missing arguments (D-133) need no code in a binding: when a call fails, its arguments are compared
  with the documented signature (`Bindings/ArgumentTypes.cpp`) and the message is made from it. So the signature must
  say exactly what the function takes (`any` for what it passes on; `integer`, not `number`, only for whole numbers), and
  a new type name has to be added to `ParseAlternative` there. `ArgumentTypeTests.cpp` walks the whole registry and
  fails for a wrong signature or an unknown type. A function whose own message says more than the signature can
  (`World:Spawn`) sets `.OwnArgumentMessages = true` on the entry that `Document` returns. Functions written in Lua
  check with `Arguments.Check` and raise with `Arguments.Fail` (`Gambit/Lua/Arguments.lua`), which name the script's line.
- Reading a member that a type or a table does not have raises an error (D-137): `Finish` and `GuardTables` do that from
  the documented names and suggest the closest one. A function that returns a table with
  documented keys (`RayHit`) makes it with `MakeResultTable`; a type with a `__index` of its own raises for unknown
  names itself.
- What a script may pass must not depend on the build configuration (D-138): check it with an error, never with an assert.
- A call that fails must leave the world as it was: check everything first, or undo it (`World:Spawn`).

Rules that keep scripts safe (each has bitten us):

- Report bad input with `ThrowScriptError(...)` (the message gets the script line). Name the function and argument;
  name the type of a value with `GetLuaTypeName`, never `sol::type_name` or `luaL_typename`.
- **Never `noexcept`** on a bound function or anything that calls the Lua API: Lua errors are C++ exceptions (D-091)
  and would end the process. No `catch (...)` that swallows between a binding and Lua.
- Optional arguments are `sol::object` parameters read with `GetOptionalArgument<T>` (sol2's `optional<T>` takes a wrong
  type for a missing one). Integers: `ToInteger`, not `is<int64_t>()`. Tables: `sol::lua_table` parameters, or
  `get_type() == sol::type::table` (a `sol::table` takes any userdata and crashes when it is read).
- Assets by path or handle: `RequireAsset<T>`. Values for a component field: `ConvertToField`. Entities to return:
  `MakeEntityObject`. The `==` of a usertype: `EqualTo<T>`.
- A call whose cost grows with the world, an argument or an asset reports it with `CountScriptWork(engine, units)`
  before it does the work, so that the watchdog stops a script that repeats it (D-064).
- Keep no `sol::` reference beyond the call, unless it was made on the engine's main thread: the script may be running in a
  coroutine, which is collected.
- Reject NaN/infinity and invalid UTF-8 before they reach components.
- Return live data as handles or proxies that re-validate (`ScriptEntity`, `FieldBinding`), never as pointers.
- Determinism (D-011): no clocks, no `std::sin` and friends (use `DMath`), no unordered iteration that scripts see,
  randomness only from `engine.GetRandom()`.
- Raw `lua_CFunction`s may use `luaL_*` only; C++ code that pushes recursively calls `luaL_checkstack`.

## 2. Events

A C++ event that scripts read: a plain struct with `HashEvent`, registered with `TypeRegistry::RegisterStruct`, then
`RegisterWorldEvent<E>(registry)` (`ECS/EventReflection.h`). `world:Events("<struct name>")` then works with no
binding code.

## 3. Document and test

- `registry.Document(name, kind, signature, description, example)` for every name: `"Table.Function"`,
  `"Type:Method"`, `"Type.Property"`. `ApiCompletenessTests.cpp` fails for anything undocumented or documented and
  missing; add new usertype objects to its walk.
- The editor stubs are generated from the same entry. Name real types in the signature (`Vec3`, `ComponentName`,
  `fun(hit: RayHit)`, `Name?: T` for a field that may be absent). What it cannot say goes on the entry that `Document`
  returns: `.Annotations` (operators, overloads, `field [string] any`), `.Values` (a table of codes such as `Key`),
  `.Stub` (a whole declaration with generics, as `Entity:Get` has). Check with `gambit api-stubs` and
  `lua-language-server --check` (D-099).
- A helper for tests (`t:ExpectPlaying(...)`) goes into the module's own binder with `AddTestMethod` and
  `RecordExpectation` (`Bindings/TestContext.h`), registered after `RegisterTestApi` and documented as
  `TestContext:ExpectPlaying`. Helpers that only one project needs are Lua modules below `Scripts/`.
- Regenerate the reference: `gambit api-docs --out docs/api/Lua.md`.
- Test from Lua with `ScriptFixture` (`GambitTests/src/Scripting/ScriptTestSupport.h`): the success path, every error
  message with `(evaluate):1:`, stale handles, and a determinism test when it changes the simulation.
- Extend the memory-limit sweep (`ScriptUnwindTests.cpp`) when a binding creates Lua values in a new way.
- Update `docs/guides/Scripting.md` when the model changes.
