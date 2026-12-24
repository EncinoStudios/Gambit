# Lua scripting

Gameplay is written in Lua 5.4 (D-041, D-060). Scripts are **content**: they declare components, systems and tests;
they never attach behaviour to entities, and gameplay state lives in components only. Every function is documented in
the `ApiRegistry` (from which the [reference](../api/Lua.md) and the editor stubs are generated); this guide explains the model.

## The model

- Every `*.lua` file below the project's `Scripts` directory is loaded, in path order. `require("Util.Math")` loads
  `Scripts/Util/Math.lua` once; `require("Gambit.<Name>")` loads a module of the engine library.
- **One Lua state per simulation world**, created for every play session and test and destroyed with it. After loading,
  the globals are frozen: assigning one raises an error. Keep state in components; keep constants and helper functions
  in locals.
- When a project is opened, every host runs the scripts in *schema mode* so that declared components exist before any
  scene loads (D-062). `System` and `Test` are recorded there, never run; `world` and `Instantiate` do not exist, so
  do not use them at the top level of a script.

```lua
Component("Spin", { Speed = 1.0, Axis = Vec3(0, 1, 0), Count = Int(0), Target = EntityRef(),
                    Mode = Enum({ "Local", "World" }, "Local") })

System("SpinSystem", {
    Phase = "Update", Order = 0,        -- defaults
    OnCreate = function(world) end,     -- optional, like OnDestroy
    OnUpdate = function(world, dt)
        for entity, transform, spin in world:Query("Transform", "Spin") do
            transform.Rotation = Quat.AngleAxis(spin.Speed * dt, spin.Axis) * transform.Rotation
        end
    end,
})
```

**Field types** are inferred from the default (number is a Float, boolean, string, `Vec2/3/4`, `Quat`, `Color`) or
named: `Int`, `UInt`, `Float`, `Double`, `Bool`, `String`, `Vec2`..`Vec4`, `Quat`, `Color3`, `Color4`, `EntityRef()`,
`Asset("Texture")`, `Enum(names, default)`, `Array(type, default)`.

**Systems** run in the scheduler's phases next to the engine's C++ systems, ordered by `Order` then name. `Phase` is
one of `Input`, `PreUpdate`, `Update`, `PrePhysics`, `Physics`, `PostPhysics`, `Animation`, `LateUpdate`, `Transform`,
`PreRender`. With `RunInEditMode = true` a system also runs while the scene is being edited.

## Working with the world

| Area | API |
|---|---|
| Entities | `world:Spawn(name?, components?)`, `Destroy`, `Find`, `FindByUUID`, `Query`, `QueryFirst`, `Count`; `entity:Get/Has/Add/Remove`, `Name`, `UUID`, `IsValid`, `Parent`, `SetParent`, `Children`, `Destroy`, `IsEnabled`, `SetEnabled`, `WorldPosition`, `WorldRotation` |
| Time and random | `world.Tick`, `world.Time`, `world.DeltaTime`, `world.Random` (`Float`, `Range`, `Int`, `Bool`, `Gaussian`, `InsideUnitSphere`); `math.random` draws from the same generator |
| Content | `world:Instantiate(prefab, options)`, `world:LoadScene(scene)`, `Data.Get/Rows/Has` |
| Events | `world:Emit(name, payload)`, `world:Events(name)` |
| Input | `Input.IsDown/WasPressed/WasReleased/GetAxis/GetAxis2D(action)`, raw keys, mouse and gamepads with `Key`, `MouseButton`, `GamepadButton`, `GamepadAxis` |
| Math | `Vec2`, `Vec3`, `Vec4`, `Quat`, `Color`, `Mat4`, `Math.*` |
| Sound | `Audio.Play/Stop/Pause/Resume/Seek`, `PlayOneShot`, `PlayMusic`, `SetBusVolume`, `GetBusVolume`, `GetDuration`, `StopAll` (`docs/guides/Audio.md`) |
| Output | `print`, `Log.Info/Warn/Error`, `Debug.DrawLine/DrawBox/DrawSphere` |
| Library | `SortedPairs`, `Table.Copy/Keys/Count`, `StateMachine` |

**Component access returns live proxies.** `entity:Get("Transform").Translation = Vec3(1, 2, 3)` writes the component,
and so does `transform.Translation.x = 5`. A vector read from a field stays bound to it; `:Copy()` makes a plain one.
Arithmetic yields plain values. A proxy whose entity or component is gone raises an error.

**Structural changes are immediate.** `world:Query` iterates a snapshot taken when the loop starts and skips entities
that no longer match (destroyed, disabled, component removed).

**Events** emitted in one tick are read in the next (D-017), by every system, whatever its phase. Payloads are copied
as plain data. Engine modules publish their C++ events under their struct names.

**`world:LoadScene`** replaces the entities after the tick's `LateUpdate` phase. Systems, tick, time and the random
generator go on; `OnCreate` does not run again.

**State machines** keep their state in a string field:

```lua
local Door = StateMachine.New({
    Field = "State", Initial = "Closed",
    States = {
        Closed = { Update = function(entity, door, dt) if door.Triggered then return "Open" end end },
        Open = { Enter = function(entity, door) Log.Info("opened", entity.Name) end },
    },
})
-- in a system: Door:Update(entity, entity:Get("Door"), dt)
```

## Determinism rules (D-011)

A simulation is a function of the scene, its seed and the input. The sandbox removes clocks, files and unsafe
libraries, draws randomness from the world and computes transcendental functions with `DMath`. The rest is up to the
script:

- **Never let the result depend on `pairs` order** of a table that is not a sequence. Use `ipairs` for sequences and
  `SortedPairs` otherwise. That order is the same in every run, but any change to the scripts may change it.
- Keep state in components: a local that changes between ticks is not saved, hashed or restored.
- `tostring` of a table or function does not identify it ("table: (address hidden)"); compare the values themselves.
- Do not rely on the order of entities with equal sort keys after `table.sort`; sort by a unique key (the UUID).

## Errors and limits

A Lua error carries file and line, is logged and recorded (`sim.run` returns `scriptErrors`, `project.info` those of
loading). A system whose callback raises is disabled for the session; the engine never crashes. A script that fails to
load fails the simulation start. Each call into Lua has a work limit and the state has a memory limit (`ScriptLimits`,
D-064). Work is counted in VM instructions, and what library and engine functions do counts too, in proportion to its
size: an endless loop is reported wherever it runs, and so is one call that takes too long. A world holds at most a
million entities; spawning into a full world is an error.

A function of the engine refuses arguments it does not take, and option tables refuse keys they do not know, so a misplaced or
misspelled option is an error and not a silent default (D-129). A trailing `nil` counts as not given.

An argument of a wrong type or a missing one is reported in the words of the reference
([Lua.md](../api/Lua.md)): the function, the position and name of the parameter, what it must be and what it got (D-133).

```
World:Destroy: argument 1 ('entity') must be an Entity, got a string
Math.Clamp: argument 1 ('value') is missing, it must be a number
Vec3 +: the right operand must be a Vec3, got a string
Math.Lerp: argument 1 ('a') must be a number, got a string
World:Spawn: call it with ':', not '.': its object must be a World, got a string
Entity.Name must be a string, got a number
```

Numeric strings are not numbers for the functions of the engine, but Lua's own `math.random` takes them; a parameter
documented as `integer` may refuse a float even when it is whole.

Reading or calling a member that a type or a table of the engine does not have is an error too, not `nil` (D-137):

```
Entity has no member 'IsVald' (did you mean 'IsValid'?)
Entity has no member 'Transform' (a component is read with entity:Get("Transform"))
RayHit has no member 'Position'
Key has no constant 'Spcae' (did you mean 'Space'?)
```

This holds for objects (`entity`, `world`, `t`, a `Vec3`, what `Physics.Raycast` returns), for types (`Vec3.Lerp`) and for
the tables `Physics`, `Math`, `Input`, `StateMachine` and so on. To ask whether something is there, use what says so:
`entity:Has(name)`, or `rawget(Physics, name)` for the tables. The tables of a script and Lua's own library behave as
in plain Lua. All of these errors are the same in every build configuration (D-138).

## Testing

`Test(name, definition)` declares a test, next to the code it tests or in a file below `Tests/` (loaded only by the test
runner, after `Scripts/`; `require` still resolves below `Scripts/`).

```lua
Test("Spin turns the entity", {
    Scene = "Scenes/Spin.gscene",   -- optional: default is an empty world with the project's scripts
    Tags = { "gameplay" },          -- optional
    Timeout = 600,                  -- optional: ticks the test may run (default 3600, at most 1,000,000)
    Seed = 7,                       -- optional: default is the project's DefaultSeed
    Run = function(t)
        local e = t.World:Spawn("S", { Transform = {}, Spin = { Speed = 2.0 } })
        t:Tick(60)
        t:ExpectEq(e:Get("Spin").Turns, 60)
    end,
})
```

Every test runs in a **fresh Lua state and a fresh world** built like any other simulation, so no test sees what another
left behind. Nothing runs between ticks unless the test asks for it. The project's systems run in every test; systems that
a file below `Tests/` declares run only in the tests of that file (D-098).

| `t` | |
|---|---|
| `t.World` | the world of the test |
| `t:Tick(n)`, `t:WaitUntil(fn, maxTicks)` | run fixed ticks; `WaitUntil` checks before each tick and fails when the ticks run out |
| `t:Press/Release(action)`, `t:SetAxis(action, v)`, `t:SetAxis2D(action, v)` | drive an input action through its bindings |
| `t:PressKey/ReleaseKey`, `t:PressMouse/ReleaseMouse`, `t:MoveMouse`, `t:SetMousePosition`, `t:Scroll`, `t:PressGamepadButton/ReleaseGamepadButton`, `t:SetGamepadAxis` | raw input |
| `t:Expect`, `t:ExpectTrue`, `t:ExpectFalse`, `t:ExpectEq`, `t:ExpectNear`, `t:ExpectError(fn, pattern)` | expectations: a failure is recorded and the test goes on; each returns whether it held |
| `t:Log(...)`, `t:Skip(reason)`, `t:RecordReplay()` | notes shown with failures; stop without failing; check determinism |

Input reaches scripts through the same `InputFrame` as a player's: it is read by the next tick. Mouse movement and
scrolling belong to that one tick; keys, buttons and axes stay until changed.

A test **fails** when an expectation does not hold, it runs out of ticks, it is not deterministic, a scene or prefab it
uses holds data that could not be read (D-097), or physics cannot simulate its content (D-113); it is an **error** when a script raises (the test, a system, `OnDestroy` or
a callback; the report has file, line, tick and traceback). An endless loop is ended by the watchdog (D-064), and a test
cannot catch its way out of the watchdog, of its `Timeout` or of a `t:Tick` where none can run (a system, a coroutine).

Expectations count wherever they are: in a callback, a system, below `pcall`. Three things do pass, so mind them:

- a test that checks nothing. The summary counts those: `12 passed (1 without an expectation)`;
- an error that the test itself swallows: with `pcall`, or by ignoring what `coroutine.resume` returned;
- `t:ExpectError(fn)` without a pattern, which any error satisfies, a typo in `fn` included. Give a part of the message; the
  file and line in front of it do not count.

```
gambit test --project P [--filter <part of a name>] [--tag T] [--verify-determinism] [--junit results.xml] [--json]
```

It prints one line per failure and a summary, and exits 0 when all tests passed, 1 otherwise (also when no test matches
or a script does not load) and 2 for wrong options. `--junit` writes a file that GitHub test reporters, GitLab and Jenkins
read, also for a project that does not open; the class of a test is its file (`Tests.Doors`). `--verify-determinism` runs every test twice and reports the first tick whose state hash
differs, or a different outcome or log; `t:RecordReplay()` does that for one test. `gambit test list` lists the tests. `Projects/FeatureTest` holds the
engine's own feature tests, which CTest runs.

## Editor support

`gambit api-stubs --out <dir> [--project P]` writes [LuaLS](https://luals.github.io) annotations (the API, and a class per
component including the project's) and a `.luarc.json`, which it does not overwrite when yours differs. `<dir>` is the
project, or the folder that the editor opens. `entity:Get("Transform")`, the variables of a `world:Query` loop, `t`, `world`
and `dt` are typed, so that a misspelled field or method is underlined. Run it again when components change. The generated
settings turn `need-check-nil` off and `type.weakNilCheck` on: `Get` returns nil for a component the entity does not have
(`Find` for an entity that is not there), and a script that expects it is right to fail there. `lua-language-server --check <dir>` reports the same in a terminal.
[`docs/api/Lua.md`](../api/Lua.md) is the reference; `gambit api-docs --out docs/api/Lua.md` regenerates it and a test
fails when it is out of date.

## Adding to the API from C++

See `.claude/skills/add-script-api/SKILL.md`.
