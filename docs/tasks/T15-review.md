# T15 review

Verdict: **APPROVE-WITH-FIXES**. The brief is covered without stubs. IK reached its targets on placed, scaled and mirrored characters, and the
deformation on the GPU agrees with the one on the CPU. What was wrong: jumps of the solvers in places that a moving target does pass, IK
that cost six times what it needs, and content made to hurt. D-139, D-140 and D-144 to D-146 are right as they stand; D-147 to D-149 add what was open
and are **to be confirmed**.

Evidence: each fix has a regression test that was seen to fail without it. Commits `T15 review: ...`.

## The two things to do

1. **D-146**: `Animation.OffsetJoint`, `FromPose`, and a foot placement that walks: up a slope the feet keep the lift of the clip and tilt,
   on stairs feet and hips follow at a limited speed, on flat ground every joint of the legs is the clip's bit for bit. The example runs in
   `PostPhysics` now; in `Update` it saw the character where it was a tick ago (D-148).
2. **Cost** of 200 limbs: 1.49 ms on average before, 0.29 ms after (0.38 ms with entities as targets, 0.32 ms with `FromPose`). It went into model matrices of
   the whole skeleton for each limb, sets and vectors made anew, and a search that took its longest way out of reach. The new
   pass gives the same bits as the old one for 2068 random poses.

## Fixed

| Area | Problem | Fix |
|---|---|---|
| Two bones | A limb whose lower bone is the longer one turned over when it was folded up. | The side of the bend comes from its plane. |
| Two bones | With uneven scales inside the limb 6 % of the targets within reach were missed. | The bend is solved for the lengths as they are. |
| Look-at | A target that passed behind the head threw it from one shoulder to the other in a tick. | It lets go behind (D-147). |
| Chain | A free chain snapped straight at the end of its reach. | It straightens over the last tenth of its length. |
| Order | A line of characters that reach for each other took the cube of their number: 122 ms for 200. | `OrderByNeeds` (Tarjan): 0.5 ms. |
| IK | A target, or a character, at a place that is not finite put numbers that are none into the pose. | The pose stays; reported for a target. |
| Weights | A weight that is not finite made the mesh vanish and deformed it again in each frame. | It counts as the mesh's own (D-149). |
| Import | A megabyte with 3000 targets on three vertices and a million corners kept the importer busy for minutes. | The copies come out of the budget (D-131). |
| Drawing | More deltas than a shader can see of a buffer were a validation error. | Drawn without targets, with a warning (D-149). |

## Checked, and right

- Paths of 300 random limbs (with and without pole, moving pole, softness), look-at in six kinds, chains: no jump. Limits and lengths hold.
- 240 random steps in which targets, some on the very hand that reaches for them, and characters are disabled, reparented and destroyed: a world and its
  copy have equal hashes in every tick. Skeletons and morph targets reloaded with other counts while they are animated.
- Bounds with weights beyond 1, negative ones, skinned and between ticks; casters outside the view; several views; layers, crossfades and
  additive layers; the validation layer is clean.
- AnimatedMorphCube, MorphStressTest (all clips), SimpleMorph and MorphPrimitivesTest rendered at four times and looked at: right.

## Left as it is

- Limits can hold a chain in a fold that is not the best one, and it can leave that in a jump. Scales of about 1 : 1.5 and more inside
  a limb leave several solutions, and it can change between them. A weight between 0 and 1 blends each joint; where pose and solution are half
  a turn apart the blend can change sides. All three are inherent and documented.
- After a reload with other targets while a clip holds the weights, the entity gets those it had before when the clip stops: nothing for new
  targets until the scene is loaded again.
- The GPU tests do not run on Windows and macOS in CI (T31). There was no real GPU here.
