# Blender

**Nobody has run these steps**: Blender is not installed where they were written. Options and their defaults were checked
against the exporters themselves, on the main branch of their repositories in December 2026: the
[documentation](https://github.com/KhronosGroup/glTF-Blender-IO/blob/main/docs/blender_docs/scene_gltf2.rst) and the
[options](https://github.com/KhronosGroup/glTF-Blender-IO/blob/main/addons/io_scene_gltf2/__init__.py) of the glTF exporter
and the [options](https://github.com/blender/blender/blob/main/source/blender/editors/io/io_obj.cc) of the OBJ exporter. The
manual on docs.blender.org could not be reached. The scripts below are run by `scripts/test_pipeline_guides.py`, but
against a stand-in for Blender. The contract is in [README](README.md).

## Export (File ▸ Export ▸ glTF 2.0)

What is not listed stays as it is by default.

| Setting | Value | Why |
|---|---|---|
| Format | glTF Binary (`.glb`) | one file |
| Remember Export Settings | on | the next export of the `.blend` file is the same |
| Include ▸ Custom Properties | on if you use them (default off) | written as `extras` |
| Include ▸ Punctual Lights, Cameras | on if wanted (default off) | also set `ImportLights`, `ImportCameras` in the engine |
| Transform ▸ +Y Up | on (default) | glTF's convention |
| Data ▸ Mesh ▸ Apply Modifiers | on, but **off for meshes with shape keys** (default off) | it prevents exporting shape keys; armatures are never applied |
| Data ▸ Mesh ▸ Tangents | on for normal maps from elsewhere (default off) | the engine generates missing ones (MikkTSpace) |
| Data ▸ Mesh ▸ Vertex Color ▸ Use Vertex Color | Active, for colours that only `cloth.bake` reads (`pinColor`) | the default, Material, writes colours that the material uses |
| Data ▸ Shape Keys, Shape Key Normals | on (default) | morph targets |
| Data ▸ Lighting ▸ Lighting Mode | Standard (default) | candela and lux, which the engine expects |
| Data ▸ Draco or Meshopt Compression; Images: WebP | off (default) | the engine reads neither: a file that requires them is refused |
| Animation ▸ Animation mode | Actions (default) or NLA Tracks | how actions become clips, see below |
| Animation ▸ Always Sample Animations | on (default) | constraints, drivers and inverse kinematics are not in glTF |

Units: keep the scene's unit scale at 1, so that a Blender unit is a metre. Apply object transforms (Object ▸ Apply ▸
All Transforms) before rigging. Name collider objects with the suffixes of the contract; the `.001` that Blender appends
does not count, and a scaled cube need not have its scale applied.

## Animation

In the mode Actions a clip is an action, with its name, but **only an action that is active on an object or stashed or
pushed down to an NLA track is exported**: stash the others in the Action Editor. A renamed NLA track names the clip
instead. In the mode NLA Tracks every track is a clip. Only transforms, pose bones and shape key values are exported; the
animation of lights, materials and physics is not. Markers: write `<model>.ganim` beside the model
([Animation](../guides/Animation.md#markers)).

## Cloth

glTF does not take the motion of the cloth modifier. Apply modifiers that add or remove vertices (Subdivision, Solidify)
before the simulation and the object's transforms too, and bake the simulation.

**As a vertex cache.** This exports the selected object's rest pose (the mesh without its modifiers) twice, as glTF and as
OBJ, and every frame of the scene as OBJ, with +Y up as `tools/gvcache.py` expects by default:

```python
import os

import bpy

scene = bpy.context.scene
folder = bpy.path.abspath("//export")
os.makedirs(f"{folder}/frames", exist_ok=True)
bpy.ops.export_scene.gltf(filepath=f"{folder}/Flag.glb", use_selection=True, export_apply=False, export_animations=False)
bpy.ops.wm.obj_export(filepath=f"{folder}/rest.obj", export_selected_objects=True, apply_modifiers=False)
bpy.ops.wm.obj_export(filepath=f"{folder}/frames/flag.obj", export_selected_objects=True, export_animation=True,
                      start_frame=scene.frame_start, end_frame=scene.frame_end)
```

```sh
python3 tools/gvcache.py --mesh Flag.glb --rest rest.obj --rate 24 --output Flag.gvcache frames/*.obj
```

`--rate` is the scene's frame rate. The first and last frame of a loop must not be the same pose
([README](README.md#writing-a-vertex-cache)).

**As shape keys**, for short loops. One key per frame, each with weight 1 on its frame alone:

```python
import bpy

loop = True  # the last frame goes on to the first
scene, cloth = bpy.context.scene, bpy.context.object  # the cloth; its modifiers keep the number of vertices
target = cloth.copy()
target.data = cloth.data.copy()
target.modifiers.clear()
target.animation_data_clear()
target.shape_key_clear()
scene.collection.objects.link(target)
target.shape_key_add(name="Basis", from_mix=False)
keys = []
for frame in range(scene.frame_start, scene.frame_end + 1):  # in order: a simulation goes on from the frame before
    scene.frame_set(frame)
    evaluated = cloth.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh = evaluated.to_mesh()
    keys.append(target.shape_key_add(name=f"Frame {frame}", from_mix=False))
    for point, vertex in zip(keys[-1].data, mesh.vertices, strict=True):
        point.co = vertex.co
    evaluated.to_mesh_clear()
for index, key in enumerate(keys):
    for at in range(len(keys) + loop):
        key.value = 1.0 if at % len(keys) == index else 0.0
        key.keyframe_insert("value", frame=scene.frame_start + at)
target.data.shape_keys.animation_data.action.name = "Wave"  # the clip
```

Then export the new object with Apply Modifiers off.
