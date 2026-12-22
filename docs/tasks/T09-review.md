# T09 review

Verdict: **APPROVE-WITH-FIXES**. The brief is covered, the passes and the resource handling are sound, and the
implementer's tests compare against independent integrals. What was wrong showed at the edges: energy between kinds of
light, small bright suns, values beyond half floats, and damaged files.

Evidence: the problems below were measured or reproduced, except the ones marked *read*, which were found by reading the
code. All rendered numbers were measured on lavapipe.

## Fixed

| Area | Problem | Fix |
|---|---|---|
| Lamps | A white metal at roughness 1 returned 31 % (head on) to 64 % (grazing) of the light of directional lights; white plastic up to 125 %. | D-065: the lobe gets `1 + F0 (1/E - 1)`, diffuse light what the dielectric layer lets through. Requested by D-048; the diffuse half is new. |
| Sky | Half-metallic white returned 63 to 80 %; rough gold under a sky was up to a quarter darker in green and blue than under the lamps as they are now. | The same balance for image-based light. |
| SH9 | With a sun of 37 times the sky's light the shaded side went negative (black). | D-066, `RemoveRinging`. |
| Prefilter | A one-degree sun gained 10 % energy at roughness 0.8 and 19 % at 1 (cube of 512), and its lobe's peak was 10 to 25 % too high. | Four times the samples from one level to the next, centred points: energy within 4 %, peak within 8 %. The bake of a 512 cube takes 0.87 s instead of 0.65 s. |
| Equirect to cube | Supersampling stopped at 4 x 4: a bright texel of a wide image could vanish in a small cube. (*read*) | As many samples as the image has texels. |
| Half floats | A sun of 100,000 lux on a smooth surface exceeds 65504 below EV 14.4 and the brightest skybox texels below EV 13, and infinity was shown as black. lavapipe clamps by itself, other GPUs write infinity (*read*). | The scene passes clamp; infinity reads as 65504. |
| Bloom | Up to six levels were summed in half floats: a picture above 11000 came out too dark. | Running averages. |
| Settings | NaN, infinite and extreme component values reached the shaders; `pow(0, 0)` at contrast 0. | Every value is bounded, what is no number is the default; broken lights are left out. |
| Failed frames | A frame that failed marked the exposure history as valid (*read*). | History is kept after the frame was submitted. |
| Teleport | Teleporting a camera kept adapting from the old place. | `Snap` starts a new history for cameras in the subtree. |
| `.hdr` | stb_image accepts a file of 53 bytes that claims 12000 x 11000 pixels and allocates 2 GB for it; pixels missing from files without run-length encoding are uninitialised. | Both are refused. Shapes other than 2:1 warn. |
| Missing environment | A missing, damaged or deleted asset left the scene black. | The built-in sky, after one error in the log. |
| New scenes | `project.new` and `scene.new` made scenes that render black. | D-067: camera, sun and sky; `template: "Empty"`. |
| CI | The tests of `fetch_hdri.py` ran in one job only. | CTest entry `Scripts.UnitTests`, all jobs. |

## The seven questions

1. **Physics.** White metal and white dielectrics return 99 to 100 % at roughness 0.3 to 1 and three angles, under a sky and
   under 6144 directional lights of the same energy; the two differ by at most 0.006 of the sky's luminance for white, gold
   and half-metallic surfaces. A test repeats this with 4096 lights. That also proves the units: a sky of 1 cd/m² equals
   lights of its luminance times solid angle in lux, through the same exposure. SH9 against the brute-force irradiance: 1.7 % of the mean (RMS) for `venice_sunset_1k`, 0.3 % for the sky, 13 % for
   `studio_small_03_1k` (small bright lamps; 10 % without the fade, which leaves negative light). The prefilter against the
   analytic lobe of a one-degree sun: every texel within 12 % of the peak from roughness 0.6 on (128 texels, a test).
   A white of metalness 0.5 still loses 16 % at roughness 1.
2. **Golden images.** T09's changes to SphereGrid (54 % of the pixels, up to 41/255), TexturedModel and DebugLines (up
   to 11/255) come from the BRDF table replacing Karis' fit, diffuse light minus the reflected share, and the fit's 6 %
   surplus of ambient light; intended. This review regenerated them again, with AlphaModes, IblSpheres and SkyboxBlurred,
   for the fixes above: SphereGrid by up to 91/255 (rough metals under the lamp), the others by at most 10/255. All golden
   images of T09 were looked at.
3. **Vulkan.** The GPU suite has no validation message with synchronization validation on; a missing barrier on purpose
   is reported, so it is active. NVRHI keeps resources alive per command list. Formats and limits are mandatory in
   Vulkan 1.3 or avoided (RGBA32F filtering, RG16F storage). Only lavapipe was run.
4. **Robustness.** See the table; the files, the assets and the extreme values have tests. Targets of zero size are an error
   (*read*), 1 x 1 works.
5. **Presentation.** A test simulates one world shown in two ways (exposure, snaps, history resets, debug lines): equal
   hashes. `LoadScene` and teleports reset the exposure, another camera has its own.
6. **Migration and D-047.** No defect found.
7. **Later tasks.** T10 multiplies its occlusion into the `ambientOcclusion` argument of `EvaluateEnvironment`, which touches
   no lamp. Notes for hosts are in the briefs of T20 and T23: nothing calls `SetRenderingSettings` yet.

## Open decisions

1. **D-065 and D-067 are the reviewer's** and need confirmation: that diffuse light is scaled for lamps too (D-048 asked
   only for their specular lobe), and that `template` defaults to `3D` in `project.new` and `scene.new`.
2. **`ClearColor` with auto exposure** is in pre-exposed units (EV 10), so it changes with the adaptation and is metered.
   With fixed exposure it is a display color. A background that should look the same in both needs a rule.
3. **Half metals** (metalness between 0 and 1) lose up to 16 % when rough, because F0 is mixed before it is compensated.
   Exact would be two lobes per light. Such texels are mostly filtered edges.
4. **The `EXPOSURE` line of `.hdr` files** is ignored, as by stb_image; Radiance divides by it.

## Not verified

- Other GPUs and drivers than lavapipe. The Windows and macOS jobs of the CI build but run no GPU tests, so MoltenVK and
  Windows drivers are untested.
- `fetch_hdri.py` against Poly Haven, and the origin of the two committed HDRIs: this environment cannot reach the site.
- The failed-frame fix has no test: no way was found to make a frame fail after its targets were made.
