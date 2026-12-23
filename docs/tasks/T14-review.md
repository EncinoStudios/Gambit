# T14 review

Verdict: **APPROVE-WITH-FIXES**. The brief is covered without stubs, and what matters most held: poses, blending and skinning
agree with second implementations, and copies of a world go on alike in the middle of anything. What was wrong lay at the
edges: fades that are changed while they run, entities that clips share with gameplay, the edit-mode preview, mirrored
poses, and files that were made to hurt. D-116 to D-127 are right as they stand; D-128 to D-132 add what was open.

Evidence: each fix has a regression test that was seen to fail without it (except the two marked under "Outside the task").
New: `AnimationEdgeTests`, `AnimationReferenceTests`, `HostileRigTests`, `ArgumentLimitTests`, additions to the others and to
`Projects/FeatureTest/Tests/Animation.lua`. Commits `T14 review: ...`; log in `T14-notes.md`.

## The two things to do

1. **`asset.info` of a model** lists its clips (duration, events), skeletons with their joints, meshes with bounds and
   the nodes with an `Animator`; of a clip, skeleton or mesh it lists that one. `asset.list` lists models by type.
2. **Dropped arguments.** Lua drops surplus arguments of every function, so every function of the API was affected. Each one now
   refuses them, by the signature in the `ApiRegistry` (D-129); a test calls them all with one argument too many.

## Fixed

| Area | Problem | Fix |
|---|---|---|
| Layers | Fading out a layer that was still fading in jumped to full weight; asking for it every tick never ended. | It fades from where it is, once. |
| Layers | `Animation.Stop` stopped the first layer of the name instead of the one numbered. | By number. |
| Layers | A clip started with negative speed stood at 0. | It starts at its end. |
| Events | A crossfade dropped events at the very start of its target. | Weighted by the middle of the tick. |
| Entities | A clip wrote all channels of the entities it moves and left them where they were when stopped. | It holds what it has curves for and gives it back (D-128). |
| Root motion | A clip that only turns lost its turn; a crossfade weakened the movement twice. | Weighted like the pose. |
| Joints | Overrides of an animator that did not advance piled up and applied long after. | They end with their tick. |
| Preview | It moved attached entities in the scene, and play from the editor differed from play from the file. | Nothing of it is in the scene (D-130). |
| Reload | A frozen pose of a skeleton that was reloaded with other joints stayed. | Dropped. |
| Tweens | They drifted over hours; numbers beyond a float wrote infinity; tiny or huge quaternions became the identity. | Time stays within a period; refused; normalized in double. |
| Drawing | A pose that mirrors the character drew it inside out. | The winding follows the pose. |
| Drawing | A skinned mesh without its animator was drawn as it is bound, not in the rest pose; another skeleton with as many joints was blended with the last one for a tick. | Rest pose; history belongs to a skeleton. |
| Import | Impossible counts and offsets read outside the file or crashed; deep hierarchies overflowed the stack; small files asked for any amount of memory; many skins took quadratic time. | D-131. |
| Import | Two nodes of one name on the way to an animated one: the clip moved the first without a word. | Reported as a problem of the clip. |

## The eight points

1. **Real exporters.** Twelve Khronos samples (CesiumMan, BrainStem, Fox, RecursiveSkeletons, RiggedFigure, RiggedSimple,
   SimpleSkin, VirtualCity, CesiumMilkTruck, BoxAnimated, InterpolationTest, AnimatedMorphCube) rendered at several times look
   right, with shadows and normals; what `AnimatedMorphCube` needs comes with T15. They hold no mirrored or vanishing joints: these
   are tests now against skinning on the CPU. To see which traps and fixes have
   a test that notices, 53 pieces of code were broken one at a time (parent order, missing bind matrices, hierarchy closure,
   unsorted keys, first keys later than 0, tangent lengths, clips of length 0, weights, quaternion signs, copies, snapping,
   shadows, ...). Eleven went unnoticed and have tests now: length of cubic rotations; events of weight 0, of frozen clips, of
   both sides of a crossfade and at rounded times; a crossfade set back; the root motion joint; shadows of a second character;
   normals where a joint vanishes; siblings of one name; tween times beyond a double. One changes nothing: skins that share a
   joint also touch by their anchors.
2. **Blending.** 300 random mixes of up to four layers (weights, masks with include, exclude and weights, additive over
   override, crossfades between clips of different coverage) agree with a second implementation in double precision within
   1e-4. It was written from D-123 and found nothing in the pose; root motion did not follow the same rule, and does now.
3. **Time.** All cases of the list are tests. After 100 000 ticks times are exact and every event fired once per loop. A clip
   that starts backwards stood still, and fades that were changed while they ran jumped: fixed.
4. **Copies and hashes.** Twelve random games (play, crossfade, stop, weights, masks, overrides, tweens, root motion, disabling) with
   a copy every 40 ticks: equal hashes at every tick. The preview did leave traces in the scene: fixed (D-130).
5. **Rendering.** The bounds hold every vertex of 50 random poses with scale. Attached props are ordinary meshes with bounds of
   their own. Prepass, shadow and forward pass skin with the same code; images equal those of a CPU-skinned mesh, also between
   ticks. The joint buffer grows without a validation error (Khronos layer and NVRHI). An animator that is disabled, stripped or destroyed
   while its mesh is drawn: tested. One limit: a draw is mirrored as a whole or not (decided by the majority of its joints).
6. **Hostile files and scripts.** Impossible counts, 50 000 nested nodes and data referred to again and again broke the import
   or took any amount of memory: fixed (D-131). Then 12 000 damaged copies of the rig and its `.ganim` (bytes, and values in the
   JSON moved, removed or replaced), those that load instantiated and played, and all animation, import and script tests under the
   address and undefined-behaviour sanitizers: nothing in the engine's animation or import. Every number of a layer set to
   NaN, infinity or extremes, alone and in pairs, gives a finite pose.
7. **Cost** (Release, 100 characters of 50 joints and 3 layers). 1.75 ms per tick before, now 1.55: a quarter went into looking
   up joint names. Unseen and stopped animators cost as much as playing ones, because the pose is state of the simulation; a layer
   of weight 0 was as dear as a visible one and is not sampled any more (0.5 ms with one of three layers visible). D-132.
8. **Later tasks.** T15: `Pose` is written anew every tick, so IK may change it in the same phase; the order is noted in its brief,
   as is what morphs must do to the bounds. T20: scrubbing a layer's time in edit mode is a preview; `asset.info` and
   `ModelUtils::ComputeBounds` serve inspector and thumbnails. T23: the cooker must take `.ganim` along, and `asset.import` does not
   copy the files that belong to a model. T27: a test walks a character by its clip's root motion against a wall while an
   upper-body layer waves.

## Considered and left as it is

- Characters of one file whose joints hang directly below a common node share a skeleton (D-116, D-122), beyond 1024 joints
  without skinning and with a warning. The guide says to give each an armature.
- `"PointLight.Color.r"` and `"PointLight.Color.x"` are two fields to a tween: both run, the later one wins.
- The root motion joint is the first joint of the skin, also when the clips move the armature above it. Taking the armature by
  itself would break files whose exporter writes constant curves for it; `RootMotionJoint` names it, and the guide says so.

## Outside the task

- `mikktspace.c:1667` (vendored) shifts a 32-bit number by 32, as T13's review noted. No other report of the sanitizers.
- `BodySources` bound a reference to a null storage in worlds without entities (undefined, without effect): fixed; only the
  sanitizer sees it.
- The virtual display of the tests started over whenever its last window closed: 4 of 60 runs failed, none of 60 with
  `-noreset`, which `scripts/test.py` passes now.

## Open decisions

None. For the orchestrator to confirm: D-128 to D-132.
