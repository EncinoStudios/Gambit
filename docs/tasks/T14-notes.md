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
4. [ ] GPU skinning
5. [ ] Tweens
6. [ ] Lua API, FeatureTest, guide, scale test

## To do later

- `World:Instantiate` and `prefab.instantiate` take prefabs only; models need it too for scripts and agents.
- The rig is not imported by any game project yet; FeatureTest gets it in checkpoint 6.
