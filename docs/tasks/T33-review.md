# T33 and T32 review

Verdict: **APPROVE-WITH-FIXES** for both. The messages and the images were right where the tasks looked; what was wrong lay beside
that: members that do not exist, errors under `pcall` and out of callbacks, a failed call that changed the world, and alpha.
D-133 to D-138 are right as they stand; no new decision was needed (D-143 to D-146 are still free), one is proposed at the end.

Evidence: tests that fail without the fix, in `MissingMemberTests`, `ArgumentTypeTests`, `StateMachineTests`, `ScriptSandboxTests`,
`ClosestNamesTests`, `SmaaRenderTests` and `Projects/FeatureTest/Tests/EntityTests.lua`; the measurement in `SmaaTruthTests`.

## The two things to do
1. **D-137.** Reading a member that a type, an engine table or a returned table (`RayHit`) does not have is an error that suggests the
   closest name. The members are those the `ApiRegistry` documents, so nothing has to be listed twice. Tables of scripts and Lua's library
   stay as they are. Successful reads cost what they did.
2. **D-138.** sol2 runs with all its checks in Dist too; the exceptions in the tests are gone and the script tests give the same number
   of assertions in Release and Dist. No other difference that a script can see was found: `GB_DIST` appears only in the asserts, and no assert
   depends on what a script passes (read through, not proven by a test).

## T33, fixed
| Problem | Fix |
|---|---|
| A script could call `__gc` of an object and destroy it twice (use after free). | It is no member (D-137). |
| A failed `World:Spawn` had drawn from the world's random generator: the simulation went on differently. | The state is restored. |
| Errors of operators under `pcall`, and of the engine's Lua library, named no line or a line of the library. | The script's line. |
| A state machine whose callback returned something that is no state blamed `Change`, or failed inside Lua. | Says which state's `Update` returned what. |
| Suggestions: other short words ("Skip" for "Step"), slow for very long names, sensitive to case. | `Core/ClosestNames`, also for the CLI. |

Every parameter of the API was called with 17 kinds of wrong values; each call that fails leaves the state hash as it was. A million failing
calls grow neither Lua's memory nor the process. The watchdog counts the work of describing an error.

## T32, fixed
- Blended pixels blended alpha too. Tonemapping writes 1 today, so nothing showed; alpha is now that of the pixel, as the brief asks.
- The guide says how good the filter is and what it does to textures and text.

## T32, against the truth
Error (root mean square, linear light, 8×8 samples) with SMAA as a part of that without:

| Scene | Part |
|---|---|
| Bars in six directions: 0.5 / 1 / 1.5 / 2 / 3 / 6 pixels wide | 0.71 / 0.56 / 0.47 / 0.43 / 0.48 / 0.48 |
| A quad turned by 2 to 88 degrees (13 angles) | 0.28 to 0.45, at 45 degrees 0.58 |
| Twelve quads / textured cubes / lit spheres | 0.48 / 0.67 / 0.82 |
| One sphere, by its size | 0.22 to 1.09 |
| Checkerboard texture, cells of 5 pixels, turned / tilted | **1.92 / 1.40** |
| Noise texture, 32 / 64 / 256 texels | 1.11 / 0.99 / 1.01 |

So SMAA is closer to the truth at edges of geometry, on average also at curves, and **not** inside textures with hard edges, where texture
filtering has done the work already. An unturned rectangle is exact without it and has slightly rounded corners with it.

Also checked: pixels without an edge bit for bit in 8-bit and 32-bit float targets; `None` takes the path of before the task (read in
the diff: same target, same pass); views of 1×1, odd sizes, a new size every frame, and two views with different settings against
fresh renderers; no validation errors; all shaders compile on macOS and Windows (their CI jobs run no GPU tests). The submodule adds nothing
visible to a CI checkout (30 to 60 s before and after). Nothing in the engine letterboxes yet: noted in T17.

## Open
- **Proposed, for a decision:** the reference can raise the threshold where depth shows no edge (`SMAA_PREDICATION`). That would spare
  textures and text on surfaces, for one more input of the edge pass. Not done: it changes D-134 to D-136 and wants a look at real scenes.
- No figure from a real GPU.
