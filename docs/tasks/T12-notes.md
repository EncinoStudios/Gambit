# T12 notes

## State
Reviewed (`T12-review.md`), which settles the points below. All deliverables done; decisions D-094..D-096. CI green on all seven jobs at 46d6119.

## Checks
- GCC Debug: `scripts/check.py` OK, 945 test cases, 1315284 assertions, 11 smoke tests.
- Clang Debug: 945 test cases, 1315281 assertions; CTest 12/12.
- GCC Release: builds without warnings.
- `gambit test --project Projects/FeatureTest --verify-determinism`: 19 passed in under 0.5 s (Debug).

## For review
- Deviation: the `Dist` no-op of `Test` and leaving `Tests/` out of packs belong to the export (note in T23.md).
- `gambit test` silences the engine log, and test worlds discard the scene's `LoadReport` (as `sim.run` does from a
  file), so data that a test scene drops on load is not reported.
- The stubs are checked to parse as Lua; LuaLS itself has not been run on them.
