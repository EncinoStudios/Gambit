# T09 notes (running log)

Checkpoints: (1) T08 follow-ups; (2) environment asset + GPU bake; (3) PBR IBL + skybox; (4) post chain; (5) HDRIs,
fetch script, docs.

## Done
- Checkpoint 1: D-046 (`.gproject` version 2, `Rendering.ExposureEV100`, `PBRNeutral` renamed to `KhronosPBRNeutral`;
  cameras get the exposure at extraction), D-047 (asset fields list their types; commands, bulk edits and Lua refuse
  known assets of another type; `Asset("Mesh", "Model")`), `RenderExtractionSystem::Snap` (subtree),
  `Entity:ResetInterpolation`, `RenderScene::HistoryEpoch`. The frame constant `Time` was already fed by the T08 review.
- Checkpoint 2: `EnvironmentMap` asset (`.hdr`, `EnvironmentImportSettings::CubeSize`, built-in procedural sky 0x401,
  SH9 projected on the CPU at load), `EnvironmentBaker` (compute: cube + mips + 6 prefiltered levels; BRDF table by a
  fullscreen pass with visible-normal sampling), `RenderResources::GetEnvironment/GetBrdfLut`; golden
  `EnvironmentCubeFaces` (checked by eye: all faces upright and unmirrored).
- Checkpoint 3: `Environment` component, IBL in `PBR.frag`, `SkyboxPass`, goldens `RendererIblSpheres`,
  `RendererSkyboxRotated/Blurred`; `RendererSphereGrid/TexturedModel/DebugLines` regenerated (the BRDF table replaces
  Karis' fit; checked by eye). HDRIs, `ATTRIBUTION.md` and `scripts/fetch_hdri.py` (+ its tests) already committed.
  `GB_UPDATE_GOLDEN=1` without a filter also rewrites `DMathReference.inl`: restore it.
  `quarry_01_1k.hdr` is not committed: no reachable source states its origin (studio_small_03 instead).
- Checkpoint 4: `PostProcess` component, `AutoExposurePass`, `BloomPass`, extended `TonemapPass`; goldens
  `Tonemapper*` and `RendererBloom` (checked by eye).
- Done: all five checkpoints; ROADMAP `review`. Environment load on lavapipe (venice 1k, 512 cube): load about 25 ms
  in Release (190 ms Debug), bake 0.4 to 0.5 s.

## Open for review

- SH9 is projected on the CPU at load, not on the GPU as one option of the brief.
- A scene without an `Environment` component and without a project default has no environment (no sky).
- `quarry_01_1k.hdr` not committed (origin not established); HDRI authors not verified (D-080 asks for an author).
- `scripts/fetch_hdri.py` was never run against Poly Haven (blocked); its tests use stand-ins and are not part of CI.
- Punctual lights have no multiple-scattering compensation (image-based light has).

## Findings
- Clang: `CC=clang CXX=clang++ cmake --preset linux-debug -B build/Clang`, then `cmake --build build/Clang -j 4` and
  `xvfb-run -a build/Clang/bin/GambitTests`.

## For the review (decided by the orchestrator)
- D-048 and D-049 are accepted, except: energy compensation must also apply to punctual and directional lights (D-048
  now says so; not implemented yet). Test it numerically, not only with a golden.
- "No component and no project default means no sky" is accepted, because an implicit sky would light 2D and UI scenes. In
  return a scene made by `scene.create`/`project.create` for 3D use must not come out black: check what these commands
  create and give the starter scene a camera, a sun and an `Environment` with the built-in sky if it lacks them.
- `scripts/fetch_hdri.py`: its no-network tests must run in CI (ctest, like the other smoke tests).
