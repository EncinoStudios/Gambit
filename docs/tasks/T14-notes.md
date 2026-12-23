# T14 running notes

## Checkpoints

1. [done] Test rig (`tools/gen_test_gltf.py` → `GambitTests/Assets/Models/Rig.glb`, `Rig.ganim`), `Skeleton` and
   `AnimationClip` assets, skinned mesh data, glTF import (`Renderer/Internal/GltfRig`, `GltfClips`), prefab layout with
   the `Animator`, `SkinnedMesh` and `BoneAttachment` components (registered; no system reads them yet). Tests:
   `GambitTests/src/Animation/AnimationImportTests.cpp`.
2. [done] Pose math (`Animation/PoseMath`, tests `PoseMathTests.cpp`); decision D-123.
3. [done] `AnimationSystem`, `BoneAttachmentSystem`, `AnimationControl` (the C++ side of the Lua API), events, root motion,
   node clips, overrides; `AttachAnimation` in `CreateSimulationWorld`. Tests: `AnimationSystemTests.cpp`,
   `AnimationTimeTests.cpp`. Decisions D-124, D-125.
4. [done] GPU skinning (skinned vertex shader variants, joint palette buffer, pose extraction and interpolation, bounds
   from the pose). Tests `SkinningRenderTests.cpp`: GPU image equals a CPU-skinned reference mesh with shadows (also
   halfway between two ticks); golden `GambitTests/Golden/SkinnedRigWalkWave.png` shows the block humanoid mid-stride
   with its right arm raised, on a ground plane with its shadow falling back and to the left.
5. [done] Tweens (`Animation/Easing`, `Animation/Tween`, `Tween` component, `TweenFinished` event). Tests `TweenTests.cpp`;
   decisions D-126 (skinned draws), D-127.
6. [done] Lua `Animation` table, models in `World:Instantiate` and `prefab.instantiate`, FeatureTest
   `Scenes/Animation.gscene` + `Tests/Animation.lua`, `docs/guides/Animation.md`, `docs/api/Lua.md`, scale test
   `AnimationScaleTests.cpp`: 100 characters, 50 joints, 3 layers = 1.75 ms per tick (GCC Release, three runs).

## For a reviewer

- D-120 names the extracted root motion `RootMotionDelta`; it is `Pose.RootMotionTranslation` / `RootMotionRotation`
  (D-124).
- Morph weight curves are imported and sampled by `AnimationCurve`, but nothing applies them yet (morph targets: T15).
- The `.ganim` sidecar is read by the importer only; packaging (export) has to take it along.
- Lua has `GetJointModel`, `SetJointModel` and `StopTween` beyond the brief's list.
- `ModelUtils::Instantiate` no longer refuses while systems run, as `PrefabUtils::Instantiate` never did.

## Review log

1. [done, a8fc56a] Arguments that a script function does not take are errors (D-129).
2. [done, ddbaa82] `asset.info` of models; fades, previews, held channels, root motion, mirrored poses (D-128, D-130).
3. [done, 7007f23] Import: limits of what a file may ask for (D-131), time in proportion to the file, fuzzing
   (`HostileRigTests.cpp`; more rounds with `GB_FUZZ_ROUNDS`, another start with `GB_FUZZ_SEED`). Blending against a second
   implementation and copies in the middle of random play (`AnimationReferenceTests.cpp`). Numbers of any size in
   animators and tweens.
4. [done, 7007f23] Cost: joint names are looked up once, layers of weight 0 are not sampled (D-132). `xvfb-run` with `-noreset`,
   because the display started over between window tests.
5. [done, dac0424 and after] 53 pieces of code broken one at a time; tests for the eleven that no test noticed. Events of a
   crossfade count its middle of the tick.
6. [done] Findings in `T14-review.md`; T14 is `done`.
