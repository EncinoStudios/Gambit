# T10 notes (implementation log)

## Done
1. Follow-up D-068: `ClearColor` is a display color. Forward pass leaves coverage in alpha; `BackgroundPass` runs after
   auto exposure; the histogram skips pixels that show the background. Goldens unchanged.

## Remaining
2. `RenderSettings` component + project defaults, normals in the prepass, debug views.
3. Cascade math + directional shadows (PCF). 4. PCSS. 5. Spot/point shadows with the budget. 6. GTAO + blur.
7. Timings and docs.

## How to check
- GCC: `python3 scripts/check.py` (build/Debug). Clang: `CC=clang CXX=clang++ cmake --preset linux-debug -B build/Clang`,
  `cmake --build build/Clang -j 4`, then `xvfb-run -a build/Clang/bin/GambitTests` and `ctest --test-dir build/Clang`.
