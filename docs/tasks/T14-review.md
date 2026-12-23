# T14 review

## For the reviewer (orchestrator)
D-116 to D-120 are mine, D-122 to D-127 the implementer's (confirmed). What I checked already, so that you can look elsewhere: joint
positions after 30 ticks match an independent evaluation of the glTF files (Python, own quaternion and hierarchy code)
within 1e-5 of the model size for Fox, CesiumMan, BrainStem, RiggedFigure, RiggedSimple and RecursiveSkeletons (840 joints, 84
skins); a tweened platform carries a character; crossfades that interrupt each other every 7 ticks do not jump.

To do:
1. **`asset.info` of a model** says nothing about what is in it. An agent needs the names and durations of the clips, the
   joints, the meshes and their bounds without opening the file (D-051). Add it, with a test.
2. `Animation.Tween(e, path, to, 0, "Linear", { Mode = "Loop" })` was accepted without an error although D-127 says that a
   loop needs a duration. Either the option was ignored because it is an extra argument, or the check is missing. No argument
   that a script passes may be ignored silently: find out whether other functions of the API do that, and decide.

Points to settle with evidence:
1. **Real exporters.** Render the Khronos samples (scratch directory only, not in the repository) and look at the images: skinned
   normals, mirrored joints, scale in joints, several skins, unskinned parts below joints. The files cover little of the
   "Traps" list in the brief: which of the traps has a test that fails without the code for it?
2. **Blending.** Layers with partial weights and masks, additive over override, crossfade between clips with different
   coverage, quaternions on opposite sides. Compare with a second, plain implementation in the test.
3. **Time.** Events with negative speed, several loops per tick, an event exactly at 0 or at the end, a clip changed in the
   middle, a crossfade whose source ends, a layer whose weight goes to 0; no drift after 100 000 ticks.
4. **Copies and hashes.** Copies in the middle of crossfades, frozen poses, overrides, tweens and root motion continue
   identically; edit-mode preview leaves scene, undo stack and hash untouched.
5. **Rendering.** Bounds never cut a limb or its shadow (also for scale, attachments and interpolation between ticks);
   prepass and forward pass agree; teleports and spawns do not smear; buffers grow without a validation error; an animator that is
   destroyed or disabled while it is drawn.
6. **Hostile files and scripts.** Fuzz skins, clips and `.ganim` like the other importers (address and undefined-behaviour
   sanitizers); clip and joint counts that exhaust memory or time.
7. **Cost.** Profile the 100 characters. What does an animator cost whose clip is stopped or that nobody sees?
8. **Later tasks.** T15 (IK between overrides and drawing, morph weights), T20 (preview and inspector), T23 (packing `.ganim`),
   T27 (upper body layer, foot IK, root motion with a character controller).
