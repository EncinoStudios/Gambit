# T15 — points for the review

What the orchestrator checked through Lua on the test rig, all exact to 1e-6 in the same tick: a hand on a falling body; a character that
moves, turns, waves and is scaled by (1.3, 0.8, -1.1); a hand on a grip held by the other hand, which IK moves; a hand on the
hand of another character, in both orders; clear errors for bad options.

## To do
1. **D-146**: `Animation.OffsetJoint`, `FromPose`, and the foot placement example for walking: up a slope, over steps, on flat ground bit
   for bit the clip. Feet do not slide or pop when the ground's height jumps (the example smooths the offsets over time).
2. **Cost**: two-bone IK takes 1.48 ms for 200 limbs, over 7 microseconds each, more than sampling and blending a whole character. The mathematics
   needs a fraction of that. Measure where it goes (names of joints looked up each tick, model matrices of the whole
   skeleton per limb, `ComputeWorldTransform` per target, allocations) and get it below 0.4 ms if nothing speaks against it.

## IK
- Second implementation or numerical check for all three solvers with random rigs, scales and limits: the joint is where it should be,
  bone lengths unchanged, limits kept, the shorter way taken, the same result from any history.
- Continuity: a target moving on a random smooth path never makes elbow or knee jump, also near full reach (with `Softness`), at the shoulder, when
  the pole crosses the line, when the look-at target passes behind the head, when a weight goes from 0 to 1.
- Circles of characters, targets that are disabled, destroyed, reparented under the character itself; animators that are off;
  the target below a joint that this very limb moves.
- Copies in the middle of anything (D-110), edit-mode preview without traces in the scene (D-130), problems (D-113), hot reload of a skeleton.

## Morph targets
- Bounds with weights beyond 1, negative ones, several at once, between ticks, with skinning; shadows of morphed casters outside the view.
- GPU against CPU for random targets, sparse and dense, with normals and tangents, mirrored entities; the frame after a weight becomes 0;
  growth of buffers; several views; two frames in flight; validation layer clean.
- Clips: weights blended across layers, crossfades and additive layers; two clips that drive different targets; a mesh reloaded with another
  number of targets.
- Hostile files (D-131): counts, sparse indices, a thousand targets on one accessor, `targetNames` of wrong length or type.
- Khronos samples rendered and looked at.
- Do the GPU tests run on Windows and macOS CI? The reports say no: T31 has it on its list, do not solve it here.

## Later tasks
T34 builds its vertex caches on the deformation pass (D-141): is its interface ready for a second source? T20: inspector and preview of IK.
T27: feet on slopes while running, hands on ledges.
