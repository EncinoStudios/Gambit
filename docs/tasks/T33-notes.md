# T33 — notes

## State
- Checkpoint a) done: arguments are compared with the documented signature once a call has failed
  (`Scripting/Bindings/ArgumentTypes.cpp`, the wrappers in `ArgumentChecks.cpp`, `Gambit/Lua/Arguments.lua` for the
  engine's Lua library); `GambitTests/src/Scripting/ArgumentTypeTests.cpp` walks the whole registry.
- Open (b): docs, skill, address sanitizer, cost.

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
