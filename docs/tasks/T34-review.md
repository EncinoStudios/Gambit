# T34 — points for the review

What the orchestrator checked with a decoder of its own, written from `FileFormats.md` alone: flag and cape decode; edges are at most 6 % too
long; the step over the loop's seam is as large as any other; the same arguments give the same bytes; a sphere that sweeps
through a hanging cloth keeps its distance to every vertex. CI compares the checked-in files byte for byte on all platforms.

## To do
1. **D-153**: loops do not shrink the cloth. Measured on `Flag.gvcache`: mean ratio of edge lengths 0.995 in free frames, 0.954 in frame 9;
   the shortest twentieth 0.92 and 0.80. Bake flag and cape anew.
2. **Lines in self-shadows.** A double-sided cloth that receives its own shadow shows faint lines along triangle edges with the default biases. Find the
   cause (normal offset with the flipped normal of a back face? depth of a sheet without thickness? two streams that differ in precision?) and fix
   it in the renderer, with a test that also covers ordinary double-sided meshes. The golden images of other scenes stay unless
   the cause is in all of them; then say so.
3. **Pipeline guides.** They rest on search excerpts. The documentation of Blender's glTF exporter is part of its source on GitHub
   (KhronosGroup/glTF-Blender-IO, `docs/`), which is reachable; try the `web-fetch` agent for vendors' pages. Check every named option against such a source, link it, and
   mark what nobody has tried. The Python of the guides can at least be parsed, and run against a stand-in where that is cheap.
4. The example in `Animation.md` does not make the checked-in flag: its `--seed 3` is missing.

## Points
- **Import options**: rotated, scaled, mirrored and skinned nodes with `_COL...` names; a body that a dynamic parent moves (compound colliders,
  D-100 ff.); instances of one mesh; light units and directions against an independent calculation, spot angles, range; camera axes; reimport after an
  option has changed; `.meta` files of older projects.
- **Loader**: random damage under the sanitizers; sizes at the limits; a block that decodes to fewer or more bytes; a cache next to a mesh that is
  reimported with other vertices.
- **Playback**: D-118's cases (negative speed, a tick longer than the cache, seek, end without loop); copies, hashes, edit mode; two entities
  with one cache at different times; interpolation between ticks at the seam; switching between cache, morphs and skinning; bounds and shadows.
- **Baker**: no pins, all pinned, one triangle, triangles without area, separate pieces, non-manifold edges, meshes of 20 000 vertices; fast
  colliders; box edges; cancellation leaves no file; limits on arguments keep the bake finite (frames times substeps times vertices).
- **Tools**: `tools/gvcache.py` with wrong input; files it writes load.

## Later tasks
T20/T21: progress and cancel in the editor. T23: `.gvcache` goes into packs. T26/T27: where cloth would help the demos.
