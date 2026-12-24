# File formats

Everything a project stores is plain text that people and agents can read, diff and edit (D-025): JSON for scenes,
prefabs, the project and asset metadata, CSV for data tables. The code is in `Gambit/Serialization` (JSON),
`Gambit/Asset` and `Gambit/Project`; the formats come from the reflection data (D-022), so a new component needs no
file code.

## JSON conventions

- UTF-8, 2-space indent, LF, a trailing newline. Keys keep the order in which the engine writes them (fields in
  registration order), so saving an unchanged file gives the same bytes and diffs stay small.
- Every format has `"Version"`, a positive integer. Files from older engines are upgraded by migration steps before they
  are read (`MigrationTable`); a file from a newer engine is refused.
- Reading is lenient where it is safe and strict where it is not. **Unknown members** (fields, components, top-level
  keys) are warnings and are ignored; **missing members** take their defaults; **malformed values** are errors that
  start with the JSON pointer of the problem (`/Entities/3/Components/Transform/Rotation: expected 4 numbers, found 3`)
  and nothing is loaded. Loaders never throw and never half-load.
- JSON has no comments.

### Values

| Field type | JSON |
|---|---|
| `bool` | `true` / `false` |
| `int32`, `uint32`, `int64`, `uint64` | integers (a whole float such as `3.0` is accepted when reading) |
| `float`, `double` | numbers, written with the shortest text that reads back exactly (`0.1`, `1.0`, `1e-05`); `NaN`, `Infinity` and `-Infinity` as strings |
| `Vec2`, `Vec3`, `Vec4` | `[x, y]`, `[x, y, z]`, `[x, y, z, w]` |
| `Color3`, `Color4` | `[r, g, b]`, `[r, g, b, a]` (linear) |
| `Quat` | `[x, y, z, w]` |
| `String` | a string (valid UTF-8) |
| `Entity`, `AssetHandle`, `UUID` | `"0x00000000DEADBEEF"` (16 hex digits when written; 1 to 16 are read; the null UUID is `"0x0000000000000000"`) |
| enum | the name of the value: `"Slow"` |
| struct | an object with one member per field |
| array | an array of the element values |

## `.gscene`

```json
{
  "Version": 1,
  "Name": "Level 1",
  "Seed": 42,
  "Settings": { "Gravity": [0.0, -9.81, 0.0] },
  "Entities": [
    {
      "UUID": "0x0000000000000001",
      "Components": {
        "Health": { "Current": 80.0, "Maximum": 100.0 },
        "Tag": { "Name": "Player" },
        "Transform": { "Translation": [1.0, 2.0, 3.0], "Rotation": [0.0, 0.0, 0.0, 1.0], "Scale": [1.0, 1.0, 1.0] }
      }
    },
    {
      "UUID": "0x0000000000000002",
      "Parent": "0x0000000000000001",
      "Components": { "Disabled": {}, "Tag": { "Name": "Hat" } }
    }
  ]
}
```

- `Seed` seeds the world's random generator. `Settings` is an object for scene-wide settings of the modules; the owner of
  each setting reads and writes its own member, nothing else interprets it.
- `Entities` are in hierarchy pre-order: roots in root order, each followed by its descendants, siblings in order. The
  order of the list **is** the sibling order, and `Parent` (left out for roots) is the only hierarchy information. The
  `ID` and `Relationship` components are not stored; neither are derived ones (`WorldTransform`) or `Inactive`, which the
  world recomputes from `Disabled` and the hierarchy.
- Components appear in name order, fields in registration order. A component that is not listed is not on the entity; an
  entity without a `Tag` is called `Entity`. Tags are `{}`.
- Script components (D-023) are components like the others, provided their schema is registered before the scene loads.
  A component whose type is unknown is a warning and is dropped, so open scenes after loading the scripts.
- Fields marked `NotSerialized` are runtime state and are not stored.

Loading (`SceneSerializer::Load`) checks everything first: UUIDs must be valid and unique, parents must exist, no cycles,
every value must fit its field; then it creates the entities in hierarchy pre-order whatever the order of the file, so
the order in which systems see entities depends on the structure only. Saving, loading and saving again gives the same
bytes, and the loaded world has the same state hash (`World::ComputeStateHash`) as the saved one. A file holds an
initial state: the seed, not the position of the random generator, the tick or the time.

## `.gprefab`

The same entity format, for one subtree (D-026):

```json
{
  "Version": 1,
  "Name": "Crate",
  "Entities": [
    { "UUID": "0x0000000000000001", "Components": { "Tag": { "Name": "Crate" } } },
    { "UUID": "0x0000000000000002", "Parent": "0x0000000000000001", "Components": { "Tag": { "Name": "Lid" } } }
  ]
}
```

The first entity is the single root. A prefab refers to no entity outside itself and to no other prefab:
`PrefabUtils::CreateFromEntity` clears references to other entities and drops `PrefabInstance` components, and loading
a file clears such references with a warning. Instantiating
(`PrefabUtils::Instantiate(world, prefab, parent, transform)`) gives every entity a new UUID (from the world's random
generator, so simulations stay deterministic), follows the references between the prefab's entities (also those inside
structs and arrays), places the root under `parent` with `transform` as its local transform, and adds a
`PrefabInstance` component `{ "Prefab": handle, "SourceEntity": uuid in the prefab file }` to every entity.

## `.gproject`

The reflected struct `ProjectSettings` after `"Version"`. A new project has these values (`Project::New`):

```json
{
  "Version": 2,
  "Name": "Demo",
  "StartScene": "Scenes/Main.gscene",
  "Directories": { "Assets": "Assets", "Scripts": "Scripts", "Data": "Data", "Scenes": "Scenes", "Comments": "Comments" },
  "SimulationHz": 60,
  "DefaultSeed": 1,
  "InputActions": "InputActions.json",
  "Rendering": { "Environment": "0x0000000000000000", "Tonemapper": "ACES", "ExposureEV100": 15.0 },
  "Export": { "OutputName": "Demo", "Compress": true },
  "Physics": { "Gravity": [0.0, -9.81, 0.0], "CollisionSteps": 1, "Layers": ["Default"], "Collisions": [],
               "MaxBodies": 10240, "MaxBodyPairs": 65536, "MaxContactConstraints": 20480 },
  "Audio": { "MaxVoices": 64, "MasterVolume": 1.0, "MusicVolume": 1.0, "SFXVolume": 1.0, "VoiceVolume": 1.0,
             "UIVolume": 1.0, "DopplerFactor": 1.0, "SpeedOfSound": 343.0 }
}
```

Paths are relative to the project directory, with forward slashes; the five directories are distinct. `SimulationHz`
is 1 to 1000. `Tonemapper` is `ACES`, `AgX`, `KhronosPBRNeutral`, `Reinhard` or `None`; `ExposureEV100` is the exposure
of every camera that does not set its own (D-046). `Rendering` also takes `Shadows` and `AmbientOcclusion` objects,
the defaults of every scene (D-058; the fields of `ShadowSettings` and `AmbientOcclusionSettings`, omitted ones keep
their defaults). `Physics` is `PhysicsSettings`: up to 32 named `Layers`, and `Collisions`
(`{ "Layer": name, "CollidesWith": [names] }`; a layer without a rule collides with every layer). Version 1 files had a linear `Exposure` multiplier (and called the
Khronos tonemapper `PBRNeutral`); they load with `ExposureEV100 = 15 - log2(Exposure)` and are written as version 2 when
saved. `Audio` is `AudioSettings` (`docs/guides/Audio.md`). The file is named `<Name>.gproject`; tools accept the file or the
directory that holds exactly one. `Project::New` also creates the folders, a default `InputActions.json` and
`Scenes/Main.gscene` with a camera, a sun and the sky (D-067; or empty), and never overwrites files that exist.

## `.meta`

Next to every asset file, `Assets/Crate.png.meta` gives the asset its handle (D-014), so that moving or renaming the file
does not break references:

```json
{
  "Version": 1,
  "Handle": "0x0000000000ABCDEF",
  "Type": "Texture",
  "ImportSettings": { "Srgb": true }
}
```

`ImportSettings` belong to the importer of the type (textures: the reflected struct `TextureImportSettings`,
`{ "Srgb": true, "GenerateMips": true, "Filter": "Linear", "WrapU": "Repeat", "WrapV": "Repeat" }`, `Filter` also
`Nearest`, wraps also `ClampToEdge` and `MirroredRepeat`; glTF models: `ModelImportSettings`,
`{ "ImportColliders": true, "ImportLights": false, "ImportCameras": false }`; audio: `Streaming`, `LoopStart`, `LoopEnd`,
`Gain`, see `docs/guides/Audio.md`; missing members take these defaults). Files that contain
assets (glTF models, D-038) list them with their handles, so that re-importing keeps references to them:

```json
{
  "Version": 1,
  "Handle": "0x00000000000A0001",
  "Type": "Model",
  "ImportSettings": {},
  "SubAssets": [
    { "Key": "Texture/Bark", "Type": "Texture", "Handle": "0x00000000000A0002" },
    { "Key": "Material/Bark", "Type": "Material", "Handle": "0x00000000000A0003" },
    { "Key": "Mesh/Trunk", "Type": "Mesh", "Handle": "0x00000000000A0004" }
  ]
}
```

The import adds the keys it sees for the first time; keys are never removed, so a mesh that disappears from the file and
comes back gets its old handle. Keys and handles are unique. A listed handle that another asset has (a `.meta` file
merged from another one, or a built-in handle) is not registered by the scan, and the next import gives its key a new
handle and rewrites the `.meta` file, with a warning. Commit the `.meta` files together with the assets. A scan of the
project (`AssetManager::Scan`) finds every file whose name says it is an asset (`DetectAssetType`: `.gscene` `.gprefab`
`.png` `.jpg` `.tga` `.bmp` (textures), `.hdr` (environments), `.glb` `.gltf` (models), `.gmat` `.lua` `.wav` `.ogg` `.mp3` `.flac`
`.ttf` `.svg` `.csv`, and `InputActions.json`) below the
asset directories (`Assets`, `Scenes`, `Data`, `Scripts`) and creates the `.meta` file of the ones that have none. It
warns about:

- **duplicate handles** (a file copied together with its `.meta`): the file that had the handle before the scan keeps
  it (on the first scan, the first file in path order), the other is not registered until it gets a new one
  (`AssetManager::AssignNewHandle`); nothing is rewritten on its own. Built-in handles (D-039) always win: a project
  asset that claims one is reported the same way;
- **orphaned** `.meta` files whose asset is gone (never deleted);
- **unreadable** `.meta` files (the asset is not registered and the file is not touched);
- a `.meta` file without a handle (a new one is assigned and the settings are kept) or with another type than the file
  name says (the file name wins);
- asset files whose names are not portable project paths (a backslash, `:`, a reserved device name such as `aux.png`):
  they are not registered and get no `.meta` file until they are renamed.

## `.gmat`

A material (D-025): the reflected struct `Material` after `"Version"` (`Renderer/Material.h`):

```json
{
  "Version": 1,
  "BaseColor": [1.0, 1.0, 1.0, 1.0],
  "BaseColorTexture": "0x00000000000A0002",
  "Metallic": 0.0,
  "Roughness": 0.5,
  "MetallicRoughnessTexture": "0x0000000000000000",
  "NormalTexture": "0x0000000000000000",
  "NormalScale": 1.0,
  "OcclusionTexture": "0x0000000000000000",
  "OcclusionStrength": 1.0,
  "EmissiveColor": [0.0, 0.0, 0.0],
  "EmissiveTexture": "0x0000000000000000",
  "EmissiveStrength": 1.0,
  "AlphaMode": "Opaque",
  "AlphaCutoff": 0.5,
  "DoubleSided": false,
  "UVTiling": [1.0, 1.0],
  "UVOffset": [0.0, 0.0]
}
```

Colors are linear; textures are handles (base color and emissive textures hold sRGB colors, the others data:
roughness in green and metallic in blue, a tangent-space normal map, occlusion in red). `AlphaMode` is `Opaque`, `Mask`
or `Blend`; every texture uses `UV * UVTiling + UVOffset`. Values must be finite.

## glTF models (`.gltf`, `.glb`)

glTF 2.0 files are read as they are (no conversion step); `.gltf` files may use external buffers and images next to them
or base64 data URIs, `.glb` files embedded ones. The file is a `Model` asset; its meshes, materials and textures are
sub-assets keyed by their glTF names (D-038), meshes with one submesh per triangle primitive. Extensions: see D-045.
Morph targets (POSITION, NORMAL and TANGENT deltas, sparse accessors, `extras.targetNames`, node and mesh `weights`,
weight animations) are imported, only the vertices they move; other target attributes are ignored with a warning.
Lengths are metres and +Y is up, as glTF says; nothing is scaled (what to export from other tools:
[docs/pipeline](../pipeline/README.md)). Generate test files with `tools/gen_test_gltf.py`.

The import settings (D-142, D-150, D-155) say what else becomes of a node:

- `ImportColliders` (on): a node whose name ends in `_COL` (triangle mesh), `_CONVEXCOL` (convex hull), `_BOXCOL`,
  `_SPHERECOL` or `_CAPSULECOL` becomes a collider and is not drawn. A number that a tool appends to keep names unique
  (`.001`, `1`) does not count. Box, sphere and capsule are fitted around the mesh's vertices along the node's axes and
  at its scale: the box around them, the sphere about the box's centre through the farthest vertex, the capsule along
  the box's longest side (a sphere when there is no straight part). Morph targets do not collide; a skinned node is
  drawn, with a warning. The collider is static until the node or one above it gets a `RigidBody`.
- `ImportLights` (off): `KHR_lights_punctual` lights (lux, candela turned into lumens, range 0 is unlimited).
- `ImportCameras` (off): cameras, never the primary one.

`gambit asset import --import-settings '{"ImportLights": true}' ...` sets them; `asset info` lists what came of them.

## Vertex caches (`.gvcache`)

A baked animation of a mesh's vertices (D-141): the position and normal of every vertex in every frame. The
`VertexCache` component plays one on the mesh of its entity (`Animation.md`); `cloth.bake` writes them,
`tools/gvcache.py` makes them from a tool's OBJ files (`docs/pipeline/`), and so can any pipeline. All numbers are little-endian.

| Offset | Type | Content |
|---|---|---|
| 0 | 4 bytes | `GVCH` |
| 4 | uint32 | version, 1 |
| 8 | uint32 | vertices, 1 to 4194304 |
| 12 | uint32 | frames, 1 to 100000 |
| 16 | float32 | frames per second, above 0 and up to 1000 |
| 20 | uint32 | 0 |
| 24 | 28 bytes per frame | the table: uint32 size of the frame's block, float32 minimum x, y, z and maximum x, y, z of its positions |

The blocks of the frames follow the table back to back, in order, and the file ends with the last one. Each is one LZ4
block (the block format, not the frame format; `lz4.block.compress(..., store_size=False)` in Python) that decompresses
to 10 bytes per vertex. So any frame can be read by itself.

**Vertex i** is source vertex i of the mesh: of a glTF mesh the vertices of the `POSITION` accessors of its triangle
primitives, one primitive after the other (`asset info` says how many as `cacheVertices`); of a built-in mesh its
vertices. Positions are in the space of the mesh, in metres.

**A decompressed frame** holds five streams of 16-bit values, one value per vertex: position x, y, z and the two parts
of the normal. Each stream is stored as differences from the vertex before (the first from 0, wrapping at 65536), first
all the low bytes and then all the high bytes: `stream s, vertex i: low byte at s * 2n + i, high byte at s * 2n + n + i`
for n vertices. Adding the differences up gives the values.

- A position is `min + (max - min) * value / 65535` per axis, with the bounds of the frame.
- A normal is octahedral, two signed values (`value / 32767`, -32768 counting as -32767): `x = a, y = b,
  z = 1 - |a| - |b|`; when z is negative, `x = (1 - |b|) * sign(a)` and `y = (1 - |a|) * sign(b)` (sign of 0 is 1);
  then normalised. To encode, divide the direction by `|x| + |y| + |z|` and fold the lower half the same way.

A looping cache goes on from the last frame to the first, so the last frame is the one before the first and not a copy
of it. The loader refuses what does not fit this description, coordinates beyond a million or not finite, and files
whose frames would decode to more than 256 MiB plus 64 times their size.

## CSV data tables

`Data/Weapons.csv` (D-027) is RFC 4180 text in UTF-8 (other encodings are errors): comma separated; fields with commas, quotes or line breaks in double quotes
(`""` for a quote inside); CRLF or LF; an optional UTF-8 byte order mark (kept when the table is saved). The first row
names the columns, each with an optional type:

```csv
Id,Damage:float,Ammo,Automatic:bool,Name
pistol,12.5,12,false,Pistol
rifle,30,30,true,"The ""Big"" Rifle"
```

- The first column holds the **unique row ids** (text). The other column names are identifiers, so scripts can write
  `Data.Get("Weapons", "pistol").Damage`.
- Types: `int` (64-bit), `float` (a double: `0.1` stays `0.1`), `bool` (`true`/`false`, any case), `string`, `asset`
  and `entity` (`0x...` UUIDs; empty is null). Typed columns read an empty cell as the default (0, false, ""). **Untyped
  columns** are inferred from their cells: all canonical integers (`7`, `-3`, not `007`) is `int`, all `true`/`false` is
  `bool`, all numbers is `float`, anything else (also a column with an empty cell) is `string`. Inferred types are not
  written back.
- Blank lines are skipped. Every row has as many fields as the header. Errors name the file, line and column:
  `Data/Weapons.csv: line 7, column 12: column 'Damage': 'abc' is not a valid float`.
- Saving writes floats with a decimal point (`30.0`), so a column of whole numbers stays a float column.

`DataRef` components (`{ "Table": "0x...", "RowId": "pistol" }`) point at a row of a table by the table's handle.

## Comment threads

`Comments/0x5C9A1D2E7B34F086.json` (D-052, D-056), one file per conversation between people and agents; created and changed by
`comment.*` commands (`docs/guides/Automation.md`), never part of exports:

```json
{
  "Version": 1,
  "Id": "0x5C9A1D2E7B34F086",
  "Target": { "Kind": "Entity", "Scene": "Scenes/Main.gscene", "Entity": "0xC984D67C924C9E8C" },
  "Author": "claude",
  "Status": "Open",
  "Created": "2026-03-14T09:26:53Z",
  "Updated": "2026-03-14T09:30:02Z",
  "Messages": [ { "Author": "claude", "Text": "Should the hat be a prefab?", "Timestamp": "2026-03-14T09:26:53Z" } ]
}
```

`Target.Kind` is `Entity` (`Scene`, `Entity`), `Component` (+ `Component`), `Asset` (`Asset` path and/or `Handle`), `File` (`File`,
optional `Line` from 1), `Feature` (`Feature`, a tag of up to 64 characters) or `Position` (`Scene`, `Position` as `[x, y, z]`).
`Status` is `Open` or `Resolved`. The file name is the `Id`; a file that is not a valid thread is reported as a warning
when the project opens and left alone.
