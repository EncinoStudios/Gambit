# T15 — notes

## Progress
- [x] a) follow-up (one-letter names); IK solvers (`Animation/IK.h`) with unit tests.
- [x] b) IK components, system, problems, script access, preview, copies and hashes, Lua tests, foot placement.
- [x] c) morph targets: import, MorphWeights, clip curves, script access, asset.info.
- [x] d) GPU deformation, readback tests, bounds, golden images.
- [x] e) guides, API docs, cost, ROADMAP `review`.

## Cost (Release, 4 cores, Mesa lavapipe)

- 100 characters (17-joint test rig, one walk layer): 0.27 ms per tick; with two two-bone legs each 1.75 ms.
- 50 176 vertices, every target moving all of them with normals: 1.6 ms per deformation with 1 active target, 2.8 ms with 4
  (about 0.2 ms recording and submitting), measured with `MorphPass` alone, waiting for the device. No real GPU here.

## Worth knowing

- The local Release build stopped on a GCC 13 false positive (`-Warray-bounds`) in `Bindings::ShortenKey`, older than
  this task (CI builds without the precompiled header and did not see it); rewritten without `std::string + const char*`.
- Morph bounds are the union of no offset and the full one per target: never too small, and not tight for a target that
  moves every vertex.
- Checked against the Khronos samples AnimatedMorphCube, MorphStressTest, SimpleMorph and MorphPrimitivesTest (not
  committed): they import without problems, and sampled weights match an independent reading of the files.
