# T32 — notes

## State
- Checkpoint a) done: the setting (`Rendering.AntiAliasing`, `RenderSettings.AntiAliasing`, `RenderView::AntiAliasing`),
  `Passes/SmaaPass`, its targets and shaders, the `Edges` debug view; the existing golden images are unchanged.
- Checkpoint b) done: `GambitTests/src/Renderer/SmaaRenderTests.cpp`.
- Checkpoint c) done: goldens `RendererSmaaOff`, `RendererSmaaOn`, `RendererSmaaEdges` (new; no existing golden was
  regenerated), `docs/guides/Rendering.md`, attribution.
- Reviewed: `T33-review.md` (one review for both tasks), with the comparison to 8×8 samples.

## Findings
- Cost, lavapipe (software, 4 cores), Release, 1280×720, the golden scene: 96 ms without, 111 to 120 ms with
  anti-aliasing per frame. No GPU was available, so no hardware figure.
- A staircase of 45° is smoothed to coverages of 0.75 and 0.25: the reference's area texture averages the two outermost
  lines that draw that staircase. The numeric test uses that as the truth for this slope.
- The search texture is point sampled (through the porting macros); the area texture and the edges bilinearly.
- No stencil mask: the weight pass runs on every pixel and returns at once where there is no edge. A stencil
  optimization would need a depth-stencil attachment per view; not worth it before a hardware measurement asks for it.
