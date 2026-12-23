---
name: write-lua-test
description: Write and run Lua gameplay tests of a Gambit project (Test(), the t context, simulated input, gambit test). Use when adding or changing a gameplay feature, component, system or script API, when a gameplay bug needs a regression test, or when `gambit test` fails.
---

# Write a Lua test

Model and the whole `t` API: `docs/guides/Scripting.md` ("Testing") and `docs/api/Lua.md` (section Testing). Examples:
`Projects/FeatureTest/Tests/`.

## Steps

1. Put the test in `Tests/<Feature>Tests.lua` (or next to the code with `Test` in a script). Name it
   `"Area: what behaves how"`; give it `Tags`.
2. Arrange the smallest world: `t.World:Spawn(name, components)`, or `Scene = "Scenes/X.gscene"` when the stored content
   is what you test.
3. Act: drive input (`t:Press`, `t:SetAxis2D`, `t:PressKey`), then `t:Tick(n)` or `t:WaitUntil(condition, maxTicks)`.
   Input is read by the next tick; a change made in one tick's events is visible in the next.
4. Assert on component values and events, not on internals: `t:ExpectEq`, `t:ExpectNear` for floating point,
   `t:ExpectError(fn, pattern)` for refused calls: always with a pattern, or a typo in `fn` passes too. Give a message
   when the values alone do not explain the failure.
5. Run `gambit test --project <dir> --filter "<name>"`, then everything with `--verify-determinism`.
6. See the test fail once (break the behaviour or the expectation): a test that cannot fail proves nothing. The summary
   counts tests "without an expectation"; there should be none unless not raising an error is what you test.

## Rules

- Tests are independent: each has its own Lua state and world. Do not pass data between them. A system that a file in
  `Tests/` declares runs only in the tests of that file.
- A scene or prefab with data that cannot be read (an unknown component, a wrong field) fails the test that uses it. Fix
  the content.
- Never wait with a guessed large tick count when a condition exists (`WaitUntil`).
- Randomness comes from `t.World.Random`; set `Seed` when the exact values matter, and prefer asserting ranges.
- A non-determinism report names the first differing tick: look for `pairs` order, locals that keep state between runs
  and anything a C++ system reads from outside the world.
- An engine feature also gets a test in `Projects/FeatureTest` (AGENTS.md rule 2), which CTest runs.
