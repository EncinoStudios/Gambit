# T33 — notes

## State
- Checkpoint a) done: arguments are compared with the documented signature once a call has failed
  (`Scripting/Bindings/ArgumentTypes.cpp`, the wrappers in `ArgumentChecks.cpp`, `Gambit/Lua/Arguments.lua` for the
  engine's Lua library); `GambitTests/src/Scripting/ArgumentTypeTests.cpp` walks the whole registry.
- Dist: without sol2's precision check, `Random:Int(7.5)` and the like are accepted as before; the tests allow it.
- Checkpoint b) done: `docs/guides/Scripting.md` and the add-script-api skill; the `Scripting:`, `Physics:` and
  `Animation:` tests and the FeatureTest project under the address sanitizer (no error; the only leak reported is 112
  bytes inside the Vulkan driver); cost below.

## Cost (Release, GCC 13, ns per iteration of a Lua loop, typical values of repeated runs on a noisy machine)
| Call | Before | After |
|---|---|---|
| `Math.Clamp(i, 0, 10)` | 68 | 70 |
| `Vec3 + Vec3` | 217 | 214 |
| `Vec3(1, 2, 3)` | 181 | 184 |
| `entity:Get("Transform")` | 186 | 188 |
| `v.x = i` | 120 | 125 |

A call that succeeds pays a `try` block and a query of the running frame; an assignment of a property of a value type
pays one more C call, which it did not have before.

## Messages before
- `World:Destroy("a")`: "stack index 2, expected userdata, received string: value is not a valid userdata (bad argument
  into 'void(const Gambit::...)')"; overloads: "sol: no matching function call ..."; Lua's own errors named
  "sol.Gambit::ScriptMathValue<...>".

## What the engine converts (kept as it was)
- Integer parameters of the binding library (`Mat4:Get`, `Random:Int`, `Int()`) refuse whole floats such as `2.0` in
  Debug and Release; Dist builds, without sol2's number precision check, take them.
- Its string parameters take no numbers and its number parameters no numeric strings. Lua's own functions
  (`math.random`, `math.randomseed`, the optional names of `load`) convert between the two.

## Signatures that were wrong
- `StateMachine:Change` / `:Update`: `entity` and `dt` are handed to the callbacks as they are (`any`).
- `TestContext:Expect*` and `:Skip`: `message` / `reason` take any value (`any`, was `string`).
- `load`: `environment` takes any value (was `table`).
- `math.randomseed`: takes a number and cuts off its fraction (was `integer`).
