# Blender

Not run for this guide (Blender is not installed where it was written): the steps follow the Blender manual, which was
read only through search results, so check the names against the manual of your version. The contract is in
[README](README.md). Manual: [glTF 2.0 exporter](https://docs.blender.org/manual/en/latest/addons/scene_gltf2.html),
[Python export operator](https://docs.blender.org/api/current/bpy.ops.export_scene.html).

## Export (File ▸ Export ▸ glTF 2.0)

| Setting | Value | Why |
|---|---|---|
| Format | glTF Binary (`.glb`) | one file |
| Transform ▸ +Y Up | on | glTF's convention |
| Data ▸ Apply Modifiers | on, **off for meshes with shape keys** | the API documentation says applying modifiers prevents exporting shape keys |
| Data ▸ Shape Keys, and Shape Key Normals | on | morph targets |
| Data ▸ Custom Properties | on if you use them | written as `extras` |
| Data ▸ Lighting ▸ Punctual Lights | only if wanted | also set `ImportLights` in the engine |
| Animation ▸ Mode | Actions (the default) or NLA Tracks | how actions become clips |

Units: keep the scene's unit scale at 1, so that a Blender unit is a metre. Apply object transforms
(Object ▸ Apply ▸ All Transforms) before rigging. Name collider objects with the suffixes of the contract; Blender's
`.001` endings do not count against them.

## Animation

Each action (or NLA track) becomes a clip; the name of the action is the name scripts play. Constraints, drivers and
inverse kinematics are not in glTF: leave sampling on (Always Sample Animations), or bake them to keys first. Markers:
write `<model>.ganim` beside the model ([Animation](../guides/Animation.md#markers)).

## Cloth

The cloth modifier's motion is not exported by glTF. Two ways:

**As a vertex cache.** Simulate and bake the cloth, then export the frames as OBJ with File ▸ Export ▸ Wavefront (.obj)
with animation on, +Y up (Up Axis Y, Forward -Z) and modifiers applied; export the rest pose the same way (the first
frame before anything moved) and the mesh as `.glb` **without** the cloth modifier applied. Then run
`tools/gvcache.py` as [README](README.md#writing-a-vertex-cache) says. The glTF export and the OBJ files must have the
same vertices in the rest pose: modifiers that add geometry (subdivision, solidify) are applied to both or to neither.

**As shape keys**, for short loops. A script makes one key per frame from the evaluated mesh
([`shape_key_add`](https://docs.blender.org/api/blender2.8/bpy.types.Object.html) is the call; evaluated meshes come
from `evaluated_depsgraph_get()`), keys each to 1 on its frame alone, and the exporter writes keys and animation.
This script was **not run**:

```python
import bpy

scene, source = bpy.context.scene, bpy.context.object  # the cloth; its modifiers keep the vertex count
target = source.copy()
target.data = source.data.copy()
target.modifiers.clear()
scene.collection.objects.link(target)
target.shape_key_add(name="Basis", from_mix=False)
for frame in range(scene.frame_start, scene.frame_end + 1):
    scene.frame_set(frame)
    evaluated = source.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh = evaluated.to_mesh()
    key = target.shape_key_add(name=f"Frame {frame}", from_mix=False)
    for point, vertex in zip(key.data, mesh.vertices):
        point.co = vertex.co
    evaluated.to_mesh_clear()
    for at, value in ((frame - 1, 0.0), (frame, 1.0), (frame + 1, 0.0)):
        key.value = value
        key.keyframe_insert("value", frame=at)
```
