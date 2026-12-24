# Maya

**Nobody has run these steps**: Maya is not installed where they were written. Autodesk's documentation on
help.autodesk.com could not be reached; what rests on search results alone is marked so. The converters were checked
against their own documentation, linked below, in December 2026. The script is run by
`scripts/test_pipeline_guides.py`, but against a stand-in for Maya, and the options of its OBJ export are unchecked. The
contract is in [README](README.md).

## Getting to glTF

We know of no glTF exporter by Autodesk. Three routes:

- **The Babylon.js exporter**, a third-party plug-in for Maya on Windows
  ([installation](https://github.com/BabylonJS/Documentation/blob/master/content/features/featuresDeepDive/Exporters/Maya.md),
  [glTF](https://github.com/BabylonJS/Documentation/blob/master/content/features/featuresDeepDive/Exporters/Maya_to_glTF.md)).
  Output format glb. By its documentation it writes skins, morph targets, cameras, several clips (Babylon ▸ Animation
  groups), custom attributes as `extras`, and turns the axes; it writes no lights. Leave Use Draco compression off: the
  engine does not read it. Its Scale factor divides: 100 makes metres of Maya's centimetres.
- **FBX, then [FBX2glTF](https://github.com/facebookincubator/FBX2glTF)** on the command line:
  `FBX2glTF --binary --blend-shape-normals --user-properties --input Hero.fbx --output Hero`. Without the second option
  morph targets have no normals of their own; the third writes user properties as `extras`. It converts lights. Its
  documentation speaks of the FBX SDK of 2019, and [Godot's fork](https://github.com/godotengine/FBX2glTF) says that it is
  no longer maintained.
- **FBX, then [Blender](Blender.md)**: import and export there.

FBX comes from the Game Exporter, which has Bake Animation and a Blendshapes option (from search results). Each conversion
can lose something: check joints, clips, morph targets and the size with `asset info`. The result must be in metres with +Y
up, and Maya works in centimetres by default. Name collider objects with the suffixes of the contract; the number that Maya
appends to a duplicate (`Crate_BOXCOL1`) does not count, and neither need its scale be frozen.

## Animation

Bake constraints, inverse kinematics and drivers to keys before the export. Blend shapes may need a bake of their own (from
search results). Markers: write `<model>.ganim` beside the model ([Animation](../guides/Animation.md#markers)).

## Cloth

**As a vertex cache.** Freeze the transforms, select the simulated mesh and run this, which writes one OBJ file per frame of
the playback range:

```python
import os

import maya.cmds as cmds

folder = os.path.join(cmds.workspace(q=True, rootDirectory=True), "export", "frames")
os.makedirs(folder, exist_ok=True)
cmds.loadPlugin("objExport", quiet=True)
first, last = (int(cmds.playbackOptions(q=True, **{end: True})) for end in ("minTime", "maxTime"))
for frame in range(first, last + 1):  # in order: a simulation goes on from the frame before
    cmds.currentTime(frame)
    cmds.file(f"{folder}/frame_{frame:05d}.obj", force=True, exportSelected=True, type="OBJexport",
              options="groups=0;ptgroups=0;materials=0;smoothing=0;normals=0")
```

The rest pose is the mesh before it was simulated: export it once as OBJ in the same way and once as glTF, from the same mesh.
Then convert, with `--scale 0.01` if the glTF file is in metres and the OBJ files in centimetres:

```sh
python3 tools/gvcache.py --mesh Flag.glb --rest rest.obj --scale 0.01 --rate 24 --output Flag.gvcache frames/*.obj
```

`--rate` is the scene's frame rate (Maya's default is 24). See [README](README.md#writing-a-vertex-cache).

**As shape keys**, for short loops: duplicate the simulated mesh at every frame, add the duplicates as targets of a
`blendShape` deformer on a copy at rest, key each target to 1 on its frame alone, and export as above.
