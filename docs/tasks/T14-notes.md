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
6. [ ] Lua API, FeatureTest, guide, scale test

## To do later

- `World:Instantiate` and `prefab.instantiate` take prefabs only; models need it too for scripts and agents.
- The rig is not imported by any game project yet; FeatureTest gets it in checkpoint 6.
