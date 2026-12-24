# Houdini

**Nobody has run these steps**: Houdini is not installed where they were written, and SideFX's documentation on
www.sidefx.com ([Import and export glTF](https://www.sidefx.com/docs/houdini/io/gltf.html),
[glTF ROP](https://www.sidefx.com/docs/houdini/nodes/sop/rop_gltf.html),
[glTF character ROP](https://www.sidefx.com/docs/houdini/nodes/sop/kinefx--rop_gltfcharacteroutput.html)) could not be
reached: what is said here about its nodes comes from search results alone. Check it against the help of your version.
The contract is in [README](README.md).

## Export

- **Props and scenes:** the glTF ROP writes an object network or a SOP to `.glb`. Animated object transforms become one
  animation, or several with Export Animations To set to Multiple Clips. Turn on the option that writes node names, so
  that collider suffixes and sub-asset names arrive. The number that Houdini appends to a copied node (`Crate_BOXCOL1`)
  does not count for the suffix.
- **Characters:** the ROP GLTF Character Output SOP writes a rigged character; several pose streams merged into its
  Animated Pose input become several clips.
- **Units and axes:** make one unit a metre and keep +Y up; check the size with `asset info`. No compression of meshes or
  textures: the engine reads PNG and JPEG and plain vertex data.

## Animation

Markers: write `<model>.ganim` beside the model ([Animation](../guides/Animation.md#markers)).

## Cloth (Vellum or another simulation)

SideFX's two glTF ROP pages disagree on whether deforming geometry is exported as morph targets, so do not count on it.
Use a vertex cache: write one OBJ file per frame (a File or Geometry ROP with an output path such as
`frames/frame_$F4.obj`) and the rest pose the same way, then

```sh
python3 tools/gvcache.py --mesh Flag.glb --rest rest.obj --rate 24 --output Flag.gvcache frames/*.obj
```

with the simulation's frame rate ([README](README.md#writing-a-vertex-cache)). The points must keep their number and order
from the rest pose to the last frame: no remeshing in the simulation and nothing after it that adds or removes points.
Export the glTF file from the rest pose of the same geometry.
