# T09 notes (running log)

Checkpoints: (1) T08 follow-ups; (2) environment asset + GPU bake; (3) PBR IBL + skybox; (4) post chain; (5) HDRIs,
fetch script, docs.

## Done
- Checkpoint 1: D-046 (`.gproject` version 2, `Rendering.ExposureEV100`, `PBRNeutral` renamed to `KhronosPBRNeutral`;
  cameras get the exposure at extraction), D-047 (asset fields list their types; commands, bulk edits and Lua refuse
  known assets of another type; `Asset("Mesh", "Model")`), `RenderExtractionSystem::Snap` (subtree),
  `Entity:ResetInterpolation`, `RenderScene::HistoryEpoch`. The frame constant `Time` was already fed by the T08 review.

## Findings
- Clang: `CC=clang CXX=clang++ cmake --preset linux-debug -B build/Clang`, then `cmake --build build/Clang -j 4` and
  `xvfb-run -a build/Clang/bin/GambitTests`.
