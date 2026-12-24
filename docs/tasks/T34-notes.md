# T34 — notes

## Progress
- [x] a) follow-up (new morph targets while a clip holds the weights); import options (colliders by name, lights, cameras), `asset.info`.
- [x] b) `.gvcache`, encoder, loader, asset type, `VertexCache` component, playback, script functions, copies and hashes.
- [x] c) decoding in the deformation pass, bounds, readback and drawing tests (the golden image is that of a baked cloth frame, with d).
- [x] d) `cloth.bake` (D-152), flag and cape in FeatureTest, golden image of a cloth on a ball.
- [x] e) shape key per frame (`Assets/Cloth/Ripple.gltf`), `docs/pipeline/`, `tools/gvcache.py`, guides, cost, ROADMAP.

## Choices and limits
- D-150 to D-152 need confirmation.
- `tools/gvcache.py` is an addition to the brief: it lets a tool without the engine or an LZ4 module write a cache from
  OBJ files (LZ4 blocks of literals). Tested by a checked-in cache of `tools/gen_test_vertex_cache.py`.
- Cloth has no self-collision, and only vertices collide. Fine meshes stretch beyond `maxStretch` with 20 substeps
  (5041 vertices: 13 percent; 7 with 40); the command warns.
- A double-sided cloth that receives its own shadows shows faint lines along triangle edges with the default shadow
  biases (seen on the flag; gone with the sun's shadows off). Not looked into: the renderer's bias, not the cache. (Fixed in the review: D-154.)

## Cost (Release, four cores, Mesa software renderer)
5041 vertices, 120 frames: 5.3 MB; load 5 ms; bake 7 s (20 substeps), 13 s (40); decode 0.03 ms per new cache frame;
0.1 to 0.2 ms CPU per drawn frame, 0.3 to 0.6 ms until the device is idle.

## Not verified
- Blender, Maya and Houdini: not installed; their documentation sites were not reachable from the session, so the guides
  rest on search results and say so. The scripts in them were not run. (Checked further in the review.)
- Real GPUs: playback was measured and checked on lavapipe only.
