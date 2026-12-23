# Third-party content

Content committed to this repository that was not made for it (D-080). Vendored code is in `ThirdParty/` with its own
licenses.

| File | Title | Author | License | Source |
|---|---|---|---|---|
| `Projects/Shared/Environments/venice_sunset_1k.hdr` | Venice Sunset (1k) | HDRI Haven (now Poly Haven) | CC0 1.0 | <https://polyhaven.com/a/venice_sunset>, copied from <https://raw.githubusercontent.com/mrdoob/three.js/dev/examples/textures/equirectangular/venice_sunset_1k.hdr> |
| `Projects/Shared/Environments/studio_small_03_1k.hdr` | Studio Small 03 (1k) | HDRI Haven (now Poly Haven) | CC0 1.0 | <https://polyhaven.com/a/studio_small_03>, copied from <https://raw.githubusercontent.com/pmndrs/drei-assets/master/hdri/studio_small_03_1k.hdr> |

How the origin was established (polyhaven.com itself was not reachable when the files were added): the three.js
examples credit Venice Sunset to HDRI Haven and its file is byte-identical to the one of `pmndrs/drei-assets`, whose
README states that its HDRIs are from HDRI Haven; Poly Haven, HDRI Haven's successor, states that its assets are CC0
(<https://github.com/Poly-Haven/Public-API>, `ToS.md`). The individual photographers were not verified.

## SMAA

Anti-aliasing (D-121) uses "SMAA: Enhanced Subpixel Morphological Antialiasing" (<https://github.com/iryoku/smaa>,
commit `71c806a838bd`, MIT), its shader and its two precomputed lookup textures, compiled into the engine from
`ThirdParty/smaa`. Copyright (C) 2013 Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego
Gutierrez; the license is `ThirdParty/smaa/LICENSE.txt`.
