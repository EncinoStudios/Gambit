# Maya

Not run for this guide (Maya is not installed where it was written), and Autodesk's documentation was read only through
search results. The contract is in [README](README.md).

## Getting to glTF

We found no Autodesk documentation of a glTF exporter in Maya. Two routes:

- **FBX, then glTF.** Export FBX with the
  [Game Exporter](https://help.autodesk.com/cloudhelp/ENU/MayaCRE-ManagingScenes/files/GUID-2DB6E7B0-04B8-4585-91E9-7D64B02D0338.htm)
  (it has presets, Bake Animation and a Blendshapes option), import it into Blender and export glTF
  ([Blender](Blender.md)). Check joints, clips and shape keys with `asset info` afterwards: each conversion can lose
  something.
- **A third-party glTF exporter plug-in.** Several exist; none was evaluated.

Whichever route: the result is metres and +Y up (Maya works in centimetres and +Y up by default, so check the size in
`asset info`), with object transforms frozen.

## Animation

Bake constraints, inverse kinematics and drivers to keys (Game Exporter ▸ Bake Animation). Blend shape animation may
need its own bake; Autodesk's article
[Export FBX files with baked blend shapes](https://www.autodesk.com/support/technical/article/caas/sfdcarticles/sfdcarticles/Export-FBX-Files-with-Baked-Blendshapes-from-Maya.html)
describes baking shapes before export. Markers: write `<model>.ganim` beside the model
([Animation](../guides/Animation.md#markers)).

## Cloth

**As a vertex cache.** Export the rest pose and each frame of the simulated mesh as OBJ (the OBJ export plug-in;
File ▸ Export Selection, one file per frame), and convert with `tools/gvcache.py --scale 0.01`
([README](README.md#writing-a-vertex-cache)). A MEL or Python loop over the timeline does the per-frame export; this one
was **not run**:

```python
import maya.cmds as cmds

cmds.loadPlugin("objExport", quiet=True)
for frame in range(int(cmds.playbackOptions(q=True, minTime=True)), int(cmds.playbackOptions(q=True, maxTime=True)) + 1):
    cmds.currentTime(frame)  # in order: a simulation computes each frame from the one before
    cmds.file(f"/tmp/frames/frame_{frame:05d}.obj", force=True, exportSelected=True, type="OBJexport",
              options="groups=0;materials=0;normals=0")
```

**As shape keys**, for short loops: duplicate the simulated mesh at every frame, add the duplicates as targets of a
[`blendShape`](https://help.autodesk.com/cloudhelp/2027/ENU/Maya-Tech-Docs/CommandsPython/blendShape.html) deformer on a
copy at rest, key each target to 1 on its frame alone, and export as above.
