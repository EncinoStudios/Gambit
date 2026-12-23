# T10 review

Verdict: **APPROVE-WITH-FIXES**. The brief is covered and the design holds: penumbrae have the analytic width in every
cascade, positions match a ray caster, and the occlusion follows a hemisphere reference. What was wrong showed at the
edges: grazing light, very large and very small scenes, wide filters close to a surface, the edges of maps and of the
light budget.

Evidence: a scratch harness rendered scenes on lavapipe and compared them with a ray caster and a hemisphere
integrator written for this review. Problems marked *read* were found by reading the code. Every fix that changes a
picture has a test that was seen to fail on the code before the review.

## Fixed

| Area | Problem | Fix |
|---|---|---|
| Grazing sun | Wide filters under a sun below about 7 degrees took up to 80 % of the light from bare ground: the receiver's slope was limited, and samples below the map's depths took empty texels for blockers. | The filter follows the receiver at any slope; D-092. |
| Large grounds | A ground of kilometres stretched the cascades' depths to its own size: acne with `D16`, holes in PCSS shadows. | Depths reach up to the part of a caster above the map; `D16` adds a step of depth to the bias. |
| Edges of maps | Filter samples beside a map counted as lit: up to 24 % of the light leaked into the shadow at a spot's cone. | Such samples are left out of the average. |
| PCSS of lamps | The blocker search was too narrow for casters nearer the light than half way: penumbrae were cut off. | It is as wide as the penumbra of the nearest caster. |
| Small scenes | Local maps started 2 cm from the light: a room of scale 0.01 was 90 % wrong. | They start at 1 mm. |
| Low lamps | A filter wider than the lamp hangs above a surface took nearly half of the light from the bare surface. | Samples that fall off the receiver's plane do not count. |
| Budget | A shadow popped when two lights traded places or one left the view. | Shadows fade by the lead over the best light left out. |
| Debug view | `Cascades` showed the bias as light on faces turned away from the sun. | They are dark. |
| Map lifetime | Scenes with other settings that take turns made up to 268 MB of maps again in every render; unneeded maps stayed for good. | Maps are kept per size and format and go after 120 renders without use. |
| Waste | All six maps of a point light were drawn whatever the view sees; the whole state was set for each caster; every renderer baked the BRDF table. | Unseen maps are skipped, state is set when it changes, one table per device. |
| Occlusion near the camera | The radius stopped at 256 pixels: a crease seen from 0.3 m at 960x720 was at 0.94 instead of 0.72, sooner at higher resolutions. | No limit in pixels; D-093. |
| Occlusion, orthographic | The blur's tolerance was a share of the distance to the camera: results differed by up to 0.19 for cameras at different heights. | A share of the height the view shows. |

## The eight questions

1. **Golden images.** All were looked at enlarged. `ShadowCascades`: the gradient on the box's front was the debug
   view's bias (fixed). The dark specks are the crease between two lit surfaces, which a PCF filter of fixed width
   darkens by up to half within `ShadowSoftness`; PCSS has none. That is inherent to the filter and now in the guide.
   The sawtooth is pixels: the pictures have no anti-aliasing. `OcclusionStairs`: the hemisphere reference has the
   same jagged step ends, so they are the silhouettes. Regenerated: `ShadowCascades`, `ShadowMapView`, `ShadowPoint`.
2. **Acne, detachment, leaks.** Sun elevations from 80 to 2 degrees, 1024 to 4096 texels, both formats, perspective
   and orthographic, grounds up to 1000 km, scenes from 0.01 units, up to 50 km from the origin, casters and lamps
   behind the camera, cube seams: apart from single silhouette pixels, where the meshes differ from the analytic
   shapes, at most 0.75 % of the pixels in shadow and 0.15 % of the lit ones are wrong (sun at 2 degrees and a filter
   radius of 0.2).
3. **Stability.** Snapping is off by 0.0001 texels at the origin, 0.016 at 1 km, 0.125 at 10 km and 0.5 at 50 km
   (float positions). Lamps in the budget do not pop; lamps that tie for its last place all go without a shadow.
4. **Penumbrae.** Fitted over analytic width is 1.00 in every cascade and across the bands, PCF and PCSS. At the cap
   the width shrinks smoothly to that of the map's share in the near cascades. The visibility under lamps is within
   0.008 of the ray caster's.
5. **Occlusion.** Plane: exactly 1. Crease, corner and stairs come out 0.03 lighter on average, 0.05 to 0.1 half way
   (six steps per side; sixteen close half of it at grazing angles). The same from 0.6 to 4 m; half resolution adds
   0.01 to 0.02 to the error (RMS). Sky is 1, nothing is NaN at 100 km. What is cut off by the screen or the near
   plane does not occlude. Low resolutions show rows at grazing angles, as the depth-only blur does not join them.
6. **Vulkan.** No message in the GPU suites with synchronization validation, which reported a missing barrier made on
   purpose. Sizes that change mid-run, and two views with other settings in one frame, have tests. No optional feature
   is used, formats and limits are mandatory in 1.3, push constants are at most 128 bytes. At most 469 MB of shadow
   maps per combination of settings in use.
7. **Cost.** The time per frame with everything on is about what it was (394 to 405 ms, before 406 to 425), because
   the work per pixel is what the settings ask for: of the slow test's scene without its sky and post-processing (308
   ms), occlusion takes 90 ms (30 at half resolution), the sun 35 to 55 ms and four lamps 160 ms, nearly all of it
   texture lookups, which are slow in software (24 per light, and 16 for PCSS). Pixels that a light does not reach
   look nothing up. Drawing the 75 casters takes 19 ms, 11 with smaller cascades. Casters are culled per cascade and
   cube face. Skipping unseen maps, setting less state and keeping maps help other scenes than this one. The Debug
   suite takes 37 s instead of 53 s.
8. **Later tasks.** Nothing blocks them. Notes are in the briefs of T14 (three vertex shaders to skin,
   `DrawCommand::Bounds` from the pose), T15 (deform once per frame, before the shadow pass), T17, T19 and T20.

## Rejected

- The specks and the jagged edges of question 1, as explained there.
- D-058, D-059 and D-069: no wrong picture and no later task speaks against them.

## Open decisions

Settled by the orchestrator: (1) D-092 and D-093 stand; ties are rare away from symmetric set-ups, and a project can raise
`MaxLocalLights`. (2) Six steps stay the default; `Steps` is there for those who want more. (3) Accepted as documented.

1. **D-092 and D-093 are the reviewer's** and need confirmation, above all that lamps that tie for the last place in
   the budget all go without a shadow. The alternative is a state per light that fades in time, which would make
   pictures depend on the frames before.
2. **Occlusion is a little light** by default. Sixteen `Steps` instead of six halve the error at grazing angles and
   double the cost.
3. **Spot cones above about 70 degrees** have coarse texels in their one map. A second map, or the cube of a point
   light, would be a new design; the guide recommends a point light.

## Not verified

- Other GPUs and drivers than lavapipe. The Windows and macOS jobs of the CI run no GPU tests, so MoltenVK and Windows
  drivers are untested (among others gathering from depth textures without comparison).
- Frame times on real hardware.
