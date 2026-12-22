# T11 review

Verdict: **APPROVE-WITH-FIXES**. The brief is covered without stubs, the bindings are generic over the TypeRegistry, and
the tests of the implementer check behaviour rather than existence. The sandbox did not hold against hostile scripts,
though: scripts could end the process, hang it, use freed memory and read addresses. That is fixed (D-064).

Evidence: everything below was reproduced before its fix, except the odd arguments of the random functions, which were
found by reading. The new tests in ScriptSandboxTests, ScriptUnwindTests, ContentBindingsTests and DeclarationTests were
also built against the code before the review (bca9c95), where they fail, hang or crash. Exceptions: two only document what
was right already (recursion, handles kept across ticks), and the test of the full world needs the new limit.

## Fixed

| Area | Problem | Fix |
|---|---|---|
| References | 3000 systems in 8 MB used up the 4096 reserved registry slots; the next reference failed in a `noexcept` constructor of sol2 and ended the process. | References and stack space are exempt from the memory cap; no slots are reserved. |
| Type errors | sol2 words its type errors in a `noexcept` function too: a wrong argument near the memory limit ended the process. | `lua_pushfstring` of engine code is exempt as well. |
| Entities | A script that keeps spawning ended the process at 1,048,575 entities (EnTT's index). | `World::MaxEntities`, `World::SetEntityLimit`; creating more is an error everywhere. |
| Types | `value.__gc(value)` and systems declared inside a coroutine led to use after free; `Vec3[Vec2()] = x` aborted; `Enum(Vec3())` crashed; scripts could remove the globals sol2 needs. | Types are sealed, scripts get their own table of globals, table parameters are `sol::lua_table`. |
| Watchdog | Endless or practically endless C loops: `xpcall(loop, loop)`, `__close`, `table.move`, `string.rep`, patterns, `table.concat` through `__index`, `table.insert` with a huge `__len`, events that repeat a table, large hierarchies. | The watchdog counts work, in C too. Lua is patched for it at build time (`ThirdParty/patches/lua.patch`). |
| Memory | Queries kept by a script held their snapshots outside of the memory cap. | The snapshot is Lua memory. |
| Determinism | `tostring` and `%p` printed addresses, `pairs` visited object keys in address order, the number of objects depended on Lua's address-keyed string cache, tables became weak when `__mode` was set late, the locale of the process, `-nan`, `math.randomseed` with floats outside the integers. | Objects are hashed by serial number, addresses are hidden, script calls run in the "C" locale, one spelling of NaN, such seeds (and `Random:Range` over infinite ranges) are refused. |
| Loading | `require` in a coroutine cached the wrong value; field types could be made after loading. | Fixed; field types are declarations. |
| Stack | Nested handlers overflowed the 1 MB stack of Windows executables. | 8 MB on every platform. |

## The five questions

1. **Reference slots.** Yes, a script could exceed 4096, and it ended the process. No number is reserved any more.
2. **Sandbox.** See the table. Evidence beyond the tests: random calls of all 453 reachable functions with odd arguments
   (Debug, Dist and AddressSanitizer builds, 1 to 2 million calls per seed), and the same with allocation failures
   injected at random (Debug and Dist, up to 54,000 per run): no crash, no sanitizer report. The AddressSanitizer build
   was made before the last two fixes (type errors, entities).
3. **Stale handles.** No defect found. Proxies hold UUIDs and paths and are resolved on every access. New test:
   entity, component, vector, struct and array proxies kept across ticks, storage growth, component removal, `LoadScene`
   (same UUIDs) and `Destroy`.
4. **Determinism.** See the table. Worlds with `LoadScene` and `Instantiate` replay to equal hashes (new test); the scripted
   600-tick simulation gives the same hash in the GCC Debug, Release, Dist and Clang Debug builds.
5. **API fit.** `RegisterBinder`, `RegisterWorldEvent` and the `ApiRegistry` serve T12, T13, T14, T16 and T18 without
   rework. Helpers that their binders need were private and are public now (`LuaBindings.h`). T12 must give each system
   call inside `t:Tick` its own budget (noted in its brief).

## Considered and left as it is

- `World:Destroy` does not count work by the size of the subtree: each entity is destroyed once and was paid for when it
  was spawned.
- A field access builds the name for its error messages every time (`TypeOfField`). An access costs 0.5 µs in Release; if
  profiles of real games show it, build the name only when an error is raised.
- D-063 (T20) and scripts in GambitRuntime (T23) are planned work, not findings.

## Open decisions

Both are settled: (1) is accepted, see D-064; (2) is fixed in `cmake/GambitConfigurations.cmake`, with a compile-time
guard in `Core/Assert.cpp`.

1. **What scripts store in the world is not capped.** The memory cap covers the Lua state. Strings and arrays in components
   are bounded per call by the work limit (the worst script tried reached 585 MB) but not over many ticks. A limit per
   string and array field, or a budget per world, would be a rule for all of the engine.
2. **Dist is built without optimization** (since T01, so left alone here): `project()` puts an empty `CMAKE_CXX_FLAGS_DIST`
   into the cache, so the `set(... CACHE)` in `cmake/GambitConfigurations.cmake` that copies the Release flags does
   nothing; the same holds for C, and `NDEBUG` is missing too. The scripted 600-tick simulation takes 1.8 s instead of
   0.2 s. With `check.py --config Dist -D "CMAKE_CXX_FLAGS_DIST=-O3 -DNDEBUG" -D "CMAKE_C_FLAGS_DIST=-O3 -DNDEBUG"`
   everything builds without warnings and passes, so setting the flags when the cached value is empty should be safe.
