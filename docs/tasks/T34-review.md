# T34 review

Verdict: **APPROVE-WITH-FIXES**. The brief is covered without stubs. The format, the playback and the GPU decoding held against everything that was tried; what was
wrong lay around them: shadows on any smooth mesh, the closing of loops, proxies that are scaled in the tool, and the errors of
`tools/gvcache.py`. D-150 to D-153 are right, D-150 with the changes of D-155. **To be confirmed: D-154, D-155, D-156.**

Evidence: each fix has a regression test that was seen to fail without it. Commits `T34 review: ...`.

## The four things to do

1. **D-153**: the blended frames get their edge lengths back. Making single edges longer crumpled the cloth, so all edges are first solved at once along the
   directions that the blended pose has. The flag in frame 9: mean 0.954 → 0.995 (free frames 0.995), shortest twentieth 0.80 → 0.91 (free 0.91);
   the cape's worst mean 0.986 → 0.997. The jerk in the blend is below that of the free frames. Both are baked anew.
2. **Lines in self-shadows**: neither the flipped normal nor the thin sheet nor the streams. A shadow filter that follows the plane of the receiver's triangle finds
   the neighbouring triangles in its way wherever a smooth surface is hollow, single-sided and static ones too: light fell to 0.34 along
   the edges with a soft filter. Samples are now lifted by what the mesh's normal and its curvature say about the neighbours (D-154). The cause was
   in all smooth meshes, so five more golden images are new: `MorphedMeshes` (it had the lines), `RendererSphereGrid`, `RendererSmaaOff`,
   `RendererSmaaOn`, `SkinnedRigWalkWave`. The frame time is the same.
3. **Pipeline guides**: Blender's options and defaults come from the source of its exporters now, Maya's converters from their documentation; docs.blender.org,
   sidefx.com and autodesk.com were refused by the network, so Houdini still rests on search results. Each guide says so at its top. New there: only active or stashed
   actions become clips, vertex colours for `pinColor`, a script that exports all that a cache needs. `scripts/test_pipeline_guides.py`
   runs scripts and commands against stand-ins. Nobody has run the tools (T31).
4. The example in `Animation.md` makes the checked-in flag, byte for byte.

## Fixed besides

| Area | Problem | Fix |
|---|---|---|
| Colliders | A cube scaled to a rail of 3 x 0.2 x 0.1 collided as a ball of radius 5.2. | Sphere and capsule fit at the node's scale (D-155). |
| Colliders | `Crate_BOXCOL1`, as Maya and Houdini number copies, was drawn. | Digits without a dot do not count either (D-155). |
| Baker | Arguments within their limits asked for weeks of work (warmup and substeps were not counted). | A limit on the steps (D-156). |
| Baker | Rotations that are none and a `PinAbove` of NaN passed the C++ interface. | Refused. |
| Baker | Closing the loop could not be cancelled. Pins that miss the mesh said nothing when a collider was there. | Progress goes on; a warning. |
| `gvcache.py` | Errors such as `gvcache: 5122`, or a traceback, for files it cannot read; vertices that touch at rest and part later were mixed up silently. | Errors name file and reason; `scripts/test_gvcache.py`. |

## Checked, and right

- 240 000 damaged caches under AddressSanitizer and UBSan; blocks that decode to more or fewer bytes; caches beside a mesh with other vertices.
- Boxes, hulls and meshes below turned, scaled and mirrored parents are hit where they are drawn; proxies below a falling body; lights against the formulas;
  options changed on reimport; files of older projects keep their handles.
- Playback with speeds and times that are extreme or not finite; a mesh that changes between cache and morph targets (now tests).
- Baker: no pins, all pinned, one triangle, no area, doubled and non-manifold triangles, separate pieces, 60 m/s colliders: finite, and no file after a cancel.

## Left as it is

- **Fine cloth.** 20 000 vertices in a strong wind crumple, and edges reach 2.4 times their length (2.0 with 60 substeps): a step carries a correction only so
  many edges far. The command warns, the guide says to stay near 5000. A solver with several levels would be a task of its own.
- Vertices collide, edges and faces do not: a box corner can come through a coarse cloth. No self-collision (D-152).
- The lift of D-154 lets a little light in at the foot of what stands on a strongly curved surface, and in the deepest folds of a coarse cloth: some triangles
  of the flag (19 x 13 vertices) show small wedges there, up to a third lighter than the shadow around them. The same poses with twice as
  many vertices along each side hardly have them, with four times as many none.
- Changing between two caches is a cut (T27). No real GPU was available here.
