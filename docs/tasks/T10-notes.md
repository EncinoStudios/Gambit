# T10 notes (implementation log)

## Done
1. Follow-up D-068: `ClearColor` is a display color. Forward pass leaves coverage in alpha; `BackgroundPass` runs after
   auto exposure; the histogram skips pixels that show the background. Goldens unchanged.

2. `ShadowSettings`/`AmbientOcclusionSettings` (project `Rendering`, component `RenderSettings`), prepass view normals,
   debug view `Normals`.
3. Directional CSM with PCF (`Renderer/Shadows/ShadowMath`, `Passes/ShadowPass`, `Include/Shadows.glsl`), debug views
   `Cascades`, `ShadowMap`. Goldens `RendererSphereGrid` and `RendererAlphaModes` changed: their suns cast by default,
   so spheres gained self-shadow terminators and the masked disk casts onto the checker plane.

4. PCSS (blocker search, penumbra from `LightAngularDiameter`); filter cap is 1/32 of the map side.

5. Spot/point shadows: 2D array (6 layers per point light, face chosen per tap), budget by brightness / distance².
   `RendererSphereGrid` changed again: its point light now casts, shading the facing rims of neighbouring spheres.

6. GTAO (`Passes/AmbientOcclusionPass`, fragment passes: GTAO, separable bilateral blur, joint bilateral upsample) and
   the `AmbientOcclusion` debug view; numeric test against the sky a long wall hides. A 0.05 tangent bias removes the
   false occlusion of pixel-snapped samples (flat surfaces give exactly 1, so the white furnace still passes).
   `RendererSphereGrid` and `RendererIblSpheres` changed: occlusion is on by default and neighbouring spheres now
   darken each other's rims.

## Remaining
7. Timings, docs (guide, D-058, D-059, D-069).

## How to check
- GCC: `python3 scripts/check.py` (build/Debug). Clang: `CC=clang CXX=clang++ cmake --preset linux-debug -B build/Clang`,
  `cmake --build build/Clang -j 4`, then `xvfb-run -a build/Clang/bin/GambitTests` and `ctest --test-dir build/Clang`.
