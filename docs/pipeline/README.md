# Bringing assets from other tools

glTF 2.0 is the contract: a tool exports a `.glb` (or `.gltf`) and the engine reads it as it is, with no conversion step
of its own. What a clip cannot say well, the motion of thousands of vertices, goes into a vertex cache (`.gvcache`).

Per tool: [Blender](Blender.md), [Maya](Maya.md), [Houdini](Houdini.md). **Nobody has run the three tools for these
guides.** Each says at its top what its steps were checked against: for Blender the exporters' source, for Maya the
documentation of third-party converters, for Houdini nothing but search results. Please correct them when you have tried
them. What is stated about the engine and about `tools/gvcache.py` is covered by its tests.

## The contract

- **Units and axes.** Metres, +Y up, right-handed, as glTF defines them. Nothing is scaled or turned on import, so a
  tool in centimetres or with +Z up converts on export. An object faces +Z in glTF.
- **One file.** Prefer `.glb`: `asset import` copies the one file it is given.
- **Names** become the names of sub-assets (`Mesh/Trunk`, clips, joints) and references follow them (D-038): keep them
  stable and unique between exports.
- **Colliders** by node name: `_COL` (the triangles), `_CONVEXCOL`, `_BOXCOL`, `_SPHERECOL`, `_CAPSULECOL`
  ([FileFormats](../guides/FileFormats.md#gltf-models-gltf-glb)). Such a node is not drawn. Digits that a tool appends to
  keep the name unique do not count (`Crate_BOXCOL.001`, `Crate_BOXCOL2`), and a proxy fits at its node's scale. Triangles
  (`_COL`) are for what stands still: a body that moves takes the other four.
- **Lights and cameras** are left out unless the import settings ask (`ImportLights`, `ImportCameras`). Lights are in
  candela and lux and shine along -Z of their node, as glTF says.
- **Markers** (animation events) are in an animation's `extras`, or in `<model>.ganim` beside the model
  ([Animation](../guides/Animation.md#markers)).
- **Skins.** Four influences per vertex and at most 1024 joints per skeleton; more is an import warning.
- **Shape keys** become morph targets with their names (`extras.targetNames`), and clips may animate their weights.
- **Triangles.** Export normals and, for normal maps, tangents (MikkTSpace; missing ones are generated).
- **Size.** A file that refers to its data over and over until it would not fit into memory is refused (256 MiB plus 64
  times the file's size).
- **No compression** of meshes or textures (Draco, Meshopt, WebP, KTX2). Extensions the engine reads: D-045 in [DECISIONS](../DECISIONS.md). Others are ignored, or an error when the file
  requires them.

## Checking an export

```sh
gambit asset import --source ~/export/Hero.glb --path Assets/Hero.glb            # warnings say what was left out
gambit asset import --source ~/export/Lamp.glb --import-settings '{"ImportLights": true}'
gambit asset info --asset Assets/Hero.glb --json
```

`asset info` lists the meshes with their bounds (a wrong unit or axis shows there first), `cacheVertices`, skeletons and
their joints, clips with durations, events and problems, and the colliders, lights and cameras. Replace a file with
`--overwrite`: it keeps its handle, so scenes keep their references.

## Simulated cloth and other moving shapes

| Way | When | Cost |
|---|---|---|
| Bake in the engine (`cloth.bake`, [Animation](../guides/Animation.md#baking-cloth)) | flags, capes, curtains, tablecloths | 10 bytes per vertex and frame |
| One shape key per frame and a clip that plays them, all in glTF | short and small: a few dozen frames | positions and normals of every vertex in every frame (24 bytes, 40 on the GPU for **all** frames at once), and a weight per frame in every key, so the clip grows with the square of the frames |
| A vertex cache (`.gvcache`) from the tool's simulation | anything longer or finer | 10 bytes per vertex and frame; two frames on the GPU |

`Projects/FeatureTest/Assets/Cloth/Ripple.gltf` (made by `tools/gen_cloth_meshes.py`, tested by `Tests/Cloth.lua`) is an
example of the second way: twelve frames, twelve targets, a linear clip whose key i has weight 1 for target i alone and
whose last key returns to the first. A mesh whose targets need more than the graphics device shows a shader at once
(128 MB on the smallest) is drawn without them, so use a cache well before that.

### Writing a vertex cache

Export the mesh as glTF in its rest pose, then one OBJ file of that pose and one per frame, all from the same mesh with
object transforms applied, and run

```sh
python3 tools/gvcache.py --mesh Flag.glb --rest rest.obj --rate 30 --output Flag.gvcache frames/*.obj
```

(`--scale 0.01` for centimetres, `--up z` for +Z up; the shell must list the frames in order, so number them with
leading zeros.) The script matches the glTF file's vertices, which the exporter split at seams and hard edges, to the
rest pose's by position, and computes the normals. Parts that touch in the rest pose and come apart later cannot be told
from each other there, which it reports. It needs only Python's standard library. Frames of a loop: the last
is the one before the first, not a copy of it. A pipeline with its own writer follows
[FileFormats](../guides/FileFormats.md#vertex-caches-gvcache).
