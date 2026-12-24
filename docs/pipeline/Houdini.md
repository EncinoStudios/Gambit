# Houdini

Not run for this guide (Houdini is not installed where it was written), and SideFX's documentation was read only through
search results. The contract is in [README](README.md). Documentation:
[Import and export glTF](https://www.sidefx.com/docs/houdini/io/gltf.html),
[glTF ROP](https://www.sidefx.com/docs/houdini/nodes/sop/rop_gltf.html),
[glTF character ROP](https://www.sidefx.com/docs/houdini/nodes/sop/kinefx--rop_gltfcharacteroutput.html).

## Export

- **Props and scenes:** the glTF ROP writes an object network or a SOP to `.glb`. Animated object transforms become one
  animation, or several with Export Animations To set to Multiple Clips. Turn on the option that writes node names, so
  that collider suffixes and sub-asset names arrive.
- **Characters:** the ROP GLTF Character Output SOP writes a rigged character; several pose streams merged into its
  Animated Pose input become several clips.
- **Units and axes:** make one unit a metre and keep +Y up; check the size with `asset info`.

## Animation

Markers: write `<model>.ganim` beside the model ([Animation](../guides/Animation.md#markers)).

## Cloth (Vellum or another simulation)

SideFX's two glTF ROP pages disagree on whether deforming geometry is exported as morph targets, so do not count on it.
Use a vertex cache: the point order stays the same over a cloth simulation, so write one OBJ per frame (a File or
Geometry ROP with an output path such as `frames/frame_$F4.obj`), and the rest pose the same way, then run
`tools/gvcache.py` ([README](README.md#writing-a-vertex-cache)). Export the glTF file of the rest pose from the same
geometry, before anything that adds or removes points (no remeshing during the simulation).
