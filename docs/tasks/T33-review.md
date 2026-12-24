# T33 and T32 — points for the review

One review for both tasks. Both hold up in the orchestrator's own checks (30 wrong calls gave good messages; the images are right).

## To do
1. **D-137**: reading a member that does not exist is an error. `e.Transform`, `Vec3.Normalized`, `t:Step(1)` answer nil today.
2. **D-138**: `Random:Int(7.5)` is refused in Debug and Release and accepted in Dist. Make Dist refuse it, remove the exception from the tests, and look
   for other differences between the configurations that a script can see (`SOL_SAFE_*`, `GB_DIST`, asserts on what scripts pass).

## T33
- Types are compared only after a call has failed: does every wrong call fail before it has changed anything? A function that takes a wrong
  value without failing (a string for an optional number, a table for a Vec3) shows nothing. Try every parameter with every kind of value.
- A function that fails for its own reason must keep its message, also when an argument looks unusual but was accepted.
- Errors out of callbacks inside engine functions (`Query` loops, state machines, `pcall`, coroutines): the right function is blamed.
- Memory: a million failing calls under `pcall` do not grow anything.

## T32
- Compare with the truth: render scenes at 8 x 8 samples and downsample in linear light; SMAA must be closer to it than `None`, for
  thin lines, slanted edges in all directions, curved and textured surfaces, bright edges against dark ones.
- `None` bit for bit as before the task, in every output format; also pixels without an edge with `SMAA`.
- Text or pixel art on textures: how much does it blur? State it in the guide.
- Views: 1 x 1, odd sizes, resizing every frame, two views with different settings, letterboxing, debug views, validation layer clean.
- The macOS and Windows compilers of shaders and the licence entry; the 65 MB submodule does not slow down a CI job noticeably.
