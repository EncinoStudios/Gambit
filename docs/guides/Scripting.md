# Lua scripting

Gameplay is written in Lua 5.4 (D-041, D-060). Scripts are **content**: they declare components, systems and tests;
they never attach behaviour to entities, and gameplay state lives in components only. Every function is documented in
the `ApiRegistry` (from which T12 generates the reference and editor stubs); this guide explains the model.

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

## Testing

`Test(name, { Run, Scene, Tags, Timeout, Seed })` declares a test next to the code it tests; the runner and
`gambit test` come with T12. From the command line, `gambit sim run --project P --ticks 60 --components Spin` runs the
scripts headless and shows the resulting component values.

## Adding to the API from C++

See `.claude/skills/add-script-api/SKILL.md`.
