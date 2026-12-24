# Gambit — Design Decisions Log

Each decision has an ID so code reviews, task briefs and comments can cite it (`D-012`).
Decisions are final unless a later entry supersedes them. Append new entries at the end.

## Foundations

**D-001 Language & build.** C++20, CMake ≥ 3.24, Ninja. Compilers: MSVC 2022, Clang ≥ 16, GCC ≥ 13,
AppleClang ≥ 15. Build configurations: `Debug`, `Release`, `Dist`. `Dist` defines `GB_DIST`, strips the
editor, ImGui debug UI and asserts; it is what `gambit export` ships. It uses the Release compiler and linker flags
(the engine refuses to compile in `Dist` without optimization or `NDEBUG`). Warnings: `-Wall -Wextra -Wpedantic`
(`/W4` on MSVC), warnings-as-errors for engine code (`GB_WARNINGS_AS_ERRORS`, ON in CI), never for ThirdParty.

**D-002 Repository layout (Hazel-like).**
```
Gambit/            engine static library   (Gambit/src/Gambit/<Module>/..., Gambit/Shaders/)
GambitEditor/      editor executable (ImGui), never shipped
GambitRuntime/     player executable used by export
GambitCLI/         `gambit` command-line tool + MCP server (headless authoring, tests, export)
GambitTests/       doctest unit/integration tests (+ golden images)
Projects/          FeatureTest project + demo projects (game content only, no C++)
ThirdParty/        git submodules pinned to release tags/commits (+ ThirdParty/CMakeLists.txt)
scripts/           quiet build/test/format scripts (Python, cross-platform)
docs/              ROADMAP, DECISIONS, tasks/, guides/, pipeline/
.claude/skills/    development skills for agents
```

**D-003 Dependencies** (submodules, pinned): glfw, NVRHI (+ its Vulkan-Headers), glm, imgui (docking),
ImGuizmo, EnTT v3.16, JoltPhysics v5.x, Lua 5.4.x, sol2 v3.5, miniaudio, stb, cgltf, nlohmann/json,
doctest, glslang (host shader compiler, built from source), nanosvg, earcut.hpp, cpp-httplib, Monocypher, lz4, xxHash.
No spdlog/fmt: logging uses `std::format`. Adding a dependency requires a DECISIONS entry (license must be
MIT/BSD/zlib/Apache-2.0/CC0/Unlicense/public domain or similarly permissive).

**D-004 Code style = Hazel.** See AGENTS.md §Style. Enforced by `.clang-format` + `scripts/format.py --check`
+ review. Namespace `Gambit`, macros prefixed `GB_`, precompiled header `gbpch.h`.

**D-005 Testing.** doctest. `GambitTests` executable registered with CTest. Every engine feature needs unit
tests; GPU tests run on any Vulkan device (lavapipe in CI/headless) and are in the doctest test suite `gpu` so they can be
skipped with `GB_TEST_NO_GPU=1`. Golden-image tests compare with per-pixel tolerance. Game-level behaviour
tests are written in Lua inside projects (D-041) and run with `gambit test`.

**D-006 Quiet tooling.** `scripts/build.py`, `scripts/test.py`, `scripts/format.py`, `scripts/check.py` print
only errors/failures plus a one-line summary; full logs go to `build/logs/`.

## Core & determinism

**D-010 Logging/asserts.** `GB_CORE_INFO/WARN/ERROR`, `GB_INFO/...` (client), `GB_CORE_ASSERT/GB_ASSERT`
(stripped in Dist), `GB_VERIFY` (always on). Log sinks: console, file, in-memory ring buffer (editor console,
automation API).

**D-011 Determinism contract.** Simulation runs on a fixed timestep (default 60 Hz, project setting). Given
the same build, same content, same seed and same per-tick input log, the simulation state hash after every
tick is bit-identical. Cross-platform determinism is a design goal (no FMA contraction, deterministic math
functions in simulation, Jolt cross-platform determinism), verified only on CI platforms.
- Compile flags: `-ffp-contract=off` (GCC/Clang), `/fp:precise` (MSVC); never `-ffast-math`.
- Simulation code must not use `std::sin/cos/tan/atan2/exp/log/pow` directly; use `Gambit::DMath` (deterministic
  implementations). Rendering/audio/editor may use std math.
- Simulation reads time only via `TimeStep`/tick counter; wall clock is forbidden in simulation.
- All randomness goes through `Gambit::Random` (PCG32) owned by the World; seeded from the scene seed.
- Single-threaded simulation system execution in a fixed, explicit order. Jolt runs with its job system but
  is deterministic by design.
- Entity creation/destruction during systems is deferred to a command buffer flushed at fixed points.
- Iteration order over entities is the EnTT pool order, which is deterministic for a deterministic operation
  sequence. Never iterate `std::unordered_map` keyed by pointers in simulation.

**D-012 Input.** Raw device input is sampled once per simulation tick into an `InputFrame` (key bitset, mouse
buttons, mouse delta quantized to 1/64 px, gamepad axes quantized to int16). Gameplay reads actions from the
project's `InputActions.json` mapping applied to the `InputFrame`. `InputLog` = seed + scene + frames;
replay = feed frames instead of devices.

**D-013 State hashing.** `World::ComputeStateHash()` = XXH64-style hash over every reflected component field
of every entity (in deterministic order) + RNG state + tick. Used by determinism tests and replay validation.

**D-014 Virtual file system.** All runtime file access goes through `VFS` with mounts: `DirectoryMount`
(editor/dev), `PackMount` (exported `.gpak`), `RemoteMount` (HTTP content server, D-071). Paths are
project-relative with forward slashes (e.g. `Assets/Meshes/Crate.glb`).

## ECS

**D-020 Strict ECS.** Entities are IDs. Components are plain data structs: public fields, default member
initializers, no virtual functions, no logic beyond trivial accessors. All behaviour lives in Systems (C++ or
Lua). Engine core services (renderer, asset manager, physics backend, audio device) are not ECS and may be
classes with behaviour.

**D-021 EnTT** behind a `World` (aka Scene) wrapper and an `Entity` handle. Every entity has `IDComponent`
(64-bit UUID) and `TagComponent` (name). Hierarchy: `RelationshipComponent` (parent UUID + ordered children).
`TransformComponent` (local TRS) → `WorldTransformComponent` computed by `TransformSystem`.

**D-022 Reflection.** A single `TypeRegistry` describes every component (name, fields, field types,
attributes: range, tooltip, color, hidden, asset type, enum names). It drives JSON serialization, the editor
inspector, Lua access, CLI/MCP get/set, the bulk (spreadsheet) editor and state hashing. Registering a
component = one registration function in its module; nothing else should need per-component code.

**D-023 Script-defined components.** Lua may declare data-only components with a schema (fields + defaults).
They are stored in EnTT named storages of a generic `DynamicComponent` and are first-class in the
TypeRegistry (serialized, inspectable, hashable).

**D-024 System scheduling.** Fixed phases per tick: `Input → PreUpdate → Update → PrePhysics → Physics →
PostPhysics → Animation → LateUpdate → Transform → PreRender(extraction)`. Systems declare phase and integer
order; ties broken by registration name. Editor (non-play) mode runs only the editor-safe subset (transform,
animation preview, render extraction).

**D-025 Serialization.** Scenes (`.gscene`), prefabs (`.gprefab`), materials (`.gmat`), project (`.gproject`),
input actions, settings: JSON (nlohmann), stable key order, 2-space indent, UUIDs as strings
(`"0x1A2B..."`) to stay diff- and AI-friendly. Every format carries `"Version"` with migration code.

**D-026 Prefabs.** A prefab is a serialized entity subtree. Instances carry `PrefabInstanceComponent`
(prefab handle + source entity UUID). Spawning at runtime creates deterministic UUIDs from the world RNG.

**D-027 Bulk/spreadsheet content.** (a) Data tables: CSV files (`Data/*.csv`, first row = column names, first
column = row id) loaded as `DataTable` assets; components reference rows via `DataRefComponent`
(table + row id) and scripts read `Data.Get("Weapons", "pistol").Damage`. (b) Bulk component editing: editor
panel + CLI command listing every entity with component X in a scene as a table (rows = entities,
columns = fields), editable and exportable/importable as CSV. Dialogue is a data table too.

## Rendering

**D-030 RHI.** NVRHI, Vulkan backend on all platforms (MoltenVK on macOS, via portability enumeration).
Vulkan is loaded dynamically (Vulkan-Hpp dynamic dispatcher); NVRHI's bundled Vulkan-Headers are used.
`GraphicsDevice` supports windowed (GLFW surface + swapchain) and headless (offscreen target) modes.
Validation layers on in Debug when available.

**D-031 Shaders.** GLSL 460 in `Gambit/Shaders/*.glsl`, compiled at build time to SPIR-V with glslang built
from source, embedded into the engine binary as generated C++ arrays (no loose shader files in exports).
Binding convention: set 0..N explicit `layout(set, binding)`; NVRHI Vulkan binding offsets set to zero, every
binding slot unique per set.

**D-032 Frame pipeline (3D).** CSM shadow pass → depth/normal prepass → SSAO (GTAO-style + bilateral
blur) → forward PBR opaque (metal/rough, IBL, punctual lights, soft shadows: PCF with PCSS-style blocker
search) → skybox → transparent → particles → bloom → tonemap (ACES fitted + Khronos PBR Neutral, exposure)
→ 2D/UI overlay → (editor: ImGui). Scene color RGBA16F. Render extraction copies ECS data into a
`RenderScene` so rendering never touches the World directly.

**D-033 IBL.** Equirectangular `.hdr` (Polyhaven, CC0) → cubemap → irradiance (SH9 or small cube) +
GGX prefiltered mip chain + BRDF LUT, generated by compute shaders at load and cached in memory.
Polyhaven is not reachable from the dev sandbox; CC0 Polyhaven HDRIs mirrored in the three.js repo are used
and `scripts/fetch_hdri.py` fetches by Polyhaven asset name when the API is reachable.

**D-034 2D.** `Renderer2D` batches quads/sprites/circles/lines and tessellated vector shapes. Pixel-perfect
mode: orthographic camera with integer scale to a reference resolution, texel snapping, nearest sampling.
Vector artwork: SVG via nanosvg → adaptive flattening → earcut fill triangulation + stroke expansion,
re-tessellated per scale bucket. Text: stb_truetype SDF atlas.

**D-035 Game UI** is ECS-based (`UIRectComponent` anchors/pivot, `UITextComponent`, `UIImageComponent`,
`UIVectorComponent`, `UIButtonComponent`) rendered by Renderer2D in screen space. ImGui is editor/debug only.

## Physics, animation, audio

**D-040 Physics = Jolt** with `JPH_CROSS_PLATFORM_DETERMINISTIC`, `JPH_DOUBLE_PRECISION` off. Components:
`RigidBodyComponent`, `BoxCollider`, `SphereCollider`, `CapsuleCollider`, `MeshCollider` (static),
`ConvexHullCollider`, `CharacterControllerComponent` (Jolt CharacterVirtual), joints (`FixedJoint`,
`HingeJoint`). Contact events are written as data into a per-tick event list readable by systems/Lua.
Physics steps exactly once per simulation tick.

**D-041 Scripting = Lua 5.4 + sol2.** Lua compiled from source with `luai_makeseed` fixed (deterministic
string hashing), `math.random` replaced by the world RNG, `os`/`io`/`debug` libraries removed, only text
chunks loaded. Scripts declare components (`Component`), systems (`System`) and tests (`Test`); they never
attach behaviour to entities. Lua test blocks run headless via `gambit test` with JUnit XML output.
Lua-language-server type stubs are generated from the TypeRegistry + API registry (`gambit api-stubs`).

**D-042 Animation.** glTF skins/clips. `AnimatorComponent` with layers (clip, time, speed, weight, blend mode
override|additive, bone mask), crossfades; evaluated in the `Animation` phase on the fixed tick. FK via pose
access from systems/Lua; IK: analytic two-bone, FABRIK chain, look-at. Morph targets with GPU blending;
baked cloth = morph-target or vertex-cache animation exported from DCC (glTF is the contract);
`gambit bake-cloth` offline PBD baker for meshes without DCC. GPU skinning.

**D-043 Audio = miniaudio** engine; `AudioSourceComponent`, `AudioListenerComponent`; playback triggered by
simulation, output-only (never feeds back into simulation). Null backend in headless/tests.

## Editor, automation, comments

**D-050 Editor** = standalone `GambitEditor` executable (ImGui docking + ImGuizmo). Every mutating editor
action is an undoable `Command` executed through the shared `CommandRegistry`.

**D-051 Automation.** `CommandRegistry` (engine library, `Gambit/Automation`) holds named commands with JSON
argument schemas, executed against an `EditorContext` (project, open scenes, selection, undo stack). Exposed
via: the `gambit` CLI (headless), `gambit mcp` (MCP stdio server for AI agents), and the running editor's
localhost JSON-RPC endpoint (`--automation-port`). Capabilities include project/scene/entity/component/asset
CRUD, script authoring, play/step/pause, screenshots (headless render), state queries, log reads, tests,
export and comments — enough for an agent to build a complete game without human input.

**D-052 Comments.** One JSON file per thread in `<Project>/Comments/`. Target kinds: `entity`
(scene + UUID), `component`, `asset`, `file` (+ line), `feature` (free tag), `position` (scene + world pos).
Author (user or agent name), status open/resolved, replies, timestamps. Visible in editor (panel, viewport
pins, inspector badge), CLI and MCP. Excluded from exports.

## Export & content delivery

**D-070 Export.** `gambit export` cooks assets, compiles Lua to text chunks (no bytecode), builds a `.gpak`
(TOC + LZ4 blocks + BLAKE2b hashes, Ed25519-signed manifest via Monocypher) and copies the `Dist`
`GambitRuntime` renamed to the game. Exports target the host platform.

**D-071 Remote content.** `--remote <url>` exports a client without the content pack: it holds only the
runtime, the server URL and the publisher public key. At runtime `RemoteMount` fetches the signed manifest and
content blocks over HTTP(S) (cpp-httplib; HTTPS when OpenSSL is available), verifies signatures/hashes, keeps
content in memory only (optionally an encrypted on-disk cache), and re-checks the manifest version for live
updates. `gambit serve` hosts packs for development.

## Content & licensing

**D-080 Third-party content.** Only CC0 or CC-BY 4.0 assets (HDRIs, models, fonts under OFL/Apache-2.0) may be
committed. Each one is listed with source URL, author and license in `ATTRIBUTION.md` at the repo root. Prefer
procedurally generated content (MeshFactory, generator scripts in `tools/`) for tests and demos; keep committed
binaries small (≤ ~4 MB each, 1k HDRIs).
For CC0 content, which asks for no credit, the publishing library may stand in for an author that could not be verified;
`ATTRIBUTION.md` says so and says how the license was established. CC-BY content always needs its author.

## Addenda (from implementation)

**D-015 DMath = musl port.** `Gambit::DMath` is a bit-exact port of musl libm 1.2.6 (MIT); NaN results are
canonicalized. Reference outputs live in `GambitTests/.../DMathReference.inl` (regenerate only with
`GB_UPDATE_GOLDEN=1` and a justification in the commit message).

**D-016 Input binding resolution.** When several bindings feed one action, the binding with the largest
magnitude wins (no summing); `InputActions.json` rejects unknown properties (strict, agent-friendly errors).

**D-017 World events are double-buffered.** At the start of tick N the event queues swap: `Events<T>().View()`
returns the complete set emitted during tick N-1 (every system sees each event exactly once, independent of
phase order); `ViewCurrent()` returns events emitted so far in tick N for same-tick consumers (e.g. PostPhysics
reading collisions). Both buffers are part of `World::Copy` and of the state hash.

**D-018 ECS details (T04).** Worlds hold a pointer to a `TypeRegistry` (global default; tests may use their
own). `TransformComponent` is optional. Disabled entities carry a derived `InactiveComponent` that systems skip.
Root ordering is preserved for authoring but not hashed. The state hash includes simulation time.

**D-019 Reflected structs, plain UUIDs, internal and derived components (T05).** `FieldType::Struct` (and arrays of
structs): a struct registered with `TypeRegistry::RegisterStruct<T>` has `FieldInfo`s like a component; its value is a
recursive `StructValue` (one `FieldValue` per field), hashed field by field with the same bytes in C++ and script
components. `FieldType::UUID` (`Attr::PlainUUID`) is an identifier that refers to nothing (never remapped). Generic
reflection never writes `Internal` components (`GetRaw(Entity)`, `SetFieldValue`, `CopyTo` and `ForEach` refuse them;
`World::Copy` is the one exception). `ComponentFlags::Derived` components (`WorldTransform`) are neither hashed (not even
their presence) nor stored. The hash seed became `Gambit.World.StateHash.2`.

**D-028 Serialization details (T05).** Documents are `nlohmann::ordered_json` (`Gambit::Json`). Floats are written as the
shortest text that reads back exactly (a float32 `0.1` is `0.1`), NaN and infinities as strings. A scene stores each
entity's `Parent` and relies on list order (hierarchy pre-order) for sibling order; `Relationship` is not stored. Entities
are always created in hierarchy pre-order, whatever the file's order. Files hold initial states: the seed, not the RNG
position. Loaders validate first and change nothing on failure; unknown members are warnings, missing ones defaults,
malformed values errors with JSON pointers. Scene `Settings` is an opaque object owned by the modules.

**D-029 Assets, projects and tables (T05).** A scan never deletes or silently rewrites: missing `.meta` files are created,
a `.meta` without a handle gets one, duplicates and unreadable metas are reported and the asset stays unregistered until
the user acts. `.gproject` is the reflected struct `ProjectSettings`. Data table `int` columns are 64-bit and `float`
columns doubles (decimals from spreadsheets stay exact); untyped columns are inferred, integers only when they are
canonical (`007` stays text), and the inferred type is not written back. Prefabs refer to no entity outside themselves and no other prefab; instances record `PrefabInstance`.

**D-036 Vulkan baseline.** Vulkan 1.3 instance/device (NVRHI uses core 1.3 entry points): timeline semaphores,
synchronization2, dynamic rendering required; shaders target SPIR-V for vulkan1.2. The `Application` owns the
`GraphicsDevice`; `--no-gpu` disables it. Golden-image tolerance: 2/255 per channel, ≤ 0.1% differing pixels.

**D-020 Simulation start.** Every simulation entry point (editor play, `sim.run`, Lua tests, runtime scene load,
replays) calls `World::BeginSimulation(seed)` exactly once: RNG reseeded from the scene seed, tick and time zeroed, events
and pending command-buffer commands cleared — so a scene played from the editor and the same scene loaded from disk
produce identical hashes. It runs before the simulation's systems are created, as for a scene just loaded from its file,
so what systems do in `OnCreate` (draw random numbers, queue commands) is part of every run alike;
`EditorContext::CreateSimulationWorld(scene, seed)` is that order for the tools.

**D-037 MikkTSpace (T08).** `ThirdParty/mikktspace` (zlib, pinned `master` commit) generates the tangents of meshes
that have none (glTF requires MikkTSpace). Tangents are `xyz` + bitangent sign in `w`, bitangent =
`sign * cross(normal, tangent)` pointing up the image: MikkTSpace sees `v' = 1 - v` because glTF's V runs down (the same
result as three.js's sign flip). Vertices whose corners get different tangents are split.

**D-038 Sub-assets (T08).** An asset file may contain assets (a glTF file is a `Model` whose meshes, materials and
textures are sub-assets). Each sub-asset has a key unique in its file (`Mesh/<name>`, `Material/<name>`,
`Texture/<name>`, `#<index>` for missing or shared names, `Texture/<name> (Linear)` for an image used both as color and
as data) and a handle of its own, listed in the file's `.meta` under `SubAssets`, so re-imports keep references. A scan
registers the listed sub-assets (the registry records `Parent` and `SubAssetKey`); an import that produces new keys adds
them to the `.meta`; keys that disappear stay listed (a sub-asset that comes back keeps its handle). A listed handle that
another asset has (another file or its sub-asset, the file itself, a built-in) is not registered (scan,
`RegisterFile`), and the next import gives its key a new handle and rewrites the `.meta`, so a model never refers to
another asset. `RegisterFile` registers the sub-assets an existing `.meta` lists, like a scan. Loading a sub-asset loads
its file; a sub-asset has no import settings of its own. `.glb`/`.gltf` files are `Model` assets (not `Mesh`).

**D-039 Built-in assets (T08).** Assets the engine provides without files have fixed small handles and the path
`builtin:<name>`: the MeshFactory primitives `0x101`.. (Cube, Sphere, Plane, Capsule, Cylinder, Cone, Torus, Quad),
the default textures `0x201`.. (White, Black, FlatNormal, Checker) and the default material `0x301`. Modules register
them in `RegisterEngineAssets`; they win over a project asset that claims the same handle, which a scan reports as a
`DuplicateHandle` and leaves unregistered (`RegisterFile` refuses it) until `AssignNewHandle` gives it its own.

**D-044 Renderer conventions (T08).** Reversed depth (D32, near 1, far 0, `Greater` tests) with GLM's zero-to-one
projections; meshes are counter-clockwise seen from outside (glTF), mirrored transforms flip the front face. Physical
light units: directional lights in lux, point and spot lights in lumens (candela = lumens / 4 pi for both), exposure
from EV100 (`1 / (1.2 * 2^EV100)`) applied to every luminance before shading (pre-exposed `RGBA16F` scene color), so
emissive colors are luminances too. A depth prepass feeds a forward pass that tests `GreaterOrEqual` against it
(identical, `invariant` positions); at most 256 lights per view in a structured buffer. The renderer reads only a
`RenderScene`, extracted in `PreRender` with previous and current tick transforms and simulated times, interpolated with
`alpha` (the shaders' `Time` is `RenderScene::GetTime(alpha)`). Each `RenderView` has a `ViewId` (a scene camera's is
its entity UUID): view targets, and later per-view temporal state, are kept per id. A `MeshRenderer`'s `SubmeshIndex`
and `MaterialOverrides` apply to `Mesh` assets; a `Model` draws its meshes with their own materials and ignores them,
with a warning, until model-level overrides are defined. GPU copies (`RenderResources`) hold their assets, so
`UnloadUnused` keeps what is drawn, and are released after `IdleFramesBeforeRelease` renders without use.

**D-045 glTF import scope (T08).** Supported (also when required): `KHR_mesh_quantization`, `KHR_texture_transform`,
`KHR_materials_emissive_strength`, `KHR_lights_punctual`; a file that requires another extension is refused, other used
extensions are ignored. A material has one UV transform (`UVTiling`/`UVOffset`, taken from the first textured slot's
`KHR_texture_transform`, rotation unsupported) and samples every texture with `TEXCOORD_0`; both limits are warnings on
import. Points and lines are skipped; skins, animations and morph targets arrive with T14.

**D-046 Exposure.** Exposure is EV100 everywhere. `ProjectSettings.Rendering` holds `ExposureEV100` (default 15,
replacing the linear `Exposure` multiplier via a `.gproject` migration); extraction passes it to every view unless
the camera's `PostProcessComponent` (T09) overrides it (manual EV100 or auto-exposure).

**D-047 Asset reference attributes accept several types.** `Attr::AssetType` holds a list of accepted
`AssetType`s (e.g. `MeshRenderer.Mesh` accepts `Mesh` and `Model`). Serialization, inspector pickers, Lua and
command schemas validate against the list.

**D-053 Command model and CLI (T06).** A command is a `CommandInfo` (dotted name, summary, argument schema in the JSON
Schema subset of MCP tools, flags `Mutating`/`Undoable`/`RequiresProject`/`RequiresScene`/`EditorOnly`/`WritesFiles`) and a
handler `(EditorContext&, const Json&) -> CommandResult`. `CommandRegistry::Execute` validates the arguments before the
handler (unknown, missing, wrong type, enum, range; defaults applied), checks the flags' preconditions, wraps undoable
commands in an undo group and never lets an exception escape. A result is success (data, message, warnings) or an error
code (`unknown-command`, `invalid-arguments`, `no-project`, `no-scene`, `not-found`, `already-exists`, `conflict`,
`unsupported`, `failed`, `internal`) with a message that names the argument and what would work. `gambit <command|words>
--option value` runs one command as one session on the project of `--project` or the current directory (its start scene
is open; `--scene` picks another), saves the scenes and tables it changed when it succeeded (never under `--dry-run`),
prints a summary or the result as JSON, and exits 0 (ok), 1 (the command failed) or 2 (usage: unknown command or option,
arguments the schema rejects). `gambit batch` runs JSON lines in one session, stops at the first failure and then saves
nothing unless `--keep-going`. Commands that write files at once carry `WritesFiles` (and `Mutating`) and are refused in dry
runs; a command that only returns data carries neither (`bulk.export-csv` returns CSV text, `bulk.write-csv` writes it). A
command that replaces a file refuses when that file is an open document with unsaved changes and closes it otherwise. A
scene whose load dropped data the build cannot read (unknown components, fields, members) is never saved over silently:
saving it is a `conflict` that names the data, unless the caller passes `discardUnknown`. The command-line parser
(`Automation/CommandLine.h`) and the batch runner (`Automation/CommandBatch.h`) belong to the engine, so every host reads
command lines and batches alike; the CLI adds only process concerns (global options, streams, exit codes).

**D-054 Undo (T06).** An `IUndoableOperation` performs its change on the first `Redo`, recording what `Undo` needs from
the state it finds, and names its documents (scene or table paths) instead of pointing at them. The generic operations
(component fields before/after, component presence, entity subtree snapshots with their UUIDs and sibling position,
reparenting, table cells and rows) are built from reflection, so new components and commands need no undo code. Every
undoable command is one step (an undo group, rolled back when the command fails); consecutive field edits with the same merge
key and target merge (drags), as do consecutive groups whose operations all carry the key and merge pairwise (a drag of
several entities through `bulk.set`), never across undo, redo or a save. Not undoable, by design: commands that write files
at once (`project.new`, `scene.save`, `asset.import`, `prefab.create`, `bulk.write-csv` — the file system is not a document
of the history), commands that change the session rather than a document (`scene.new`, `scene.close`, `undo`, `redo`) and
comments (`comment.*`: project data that is written whenever it changes, D-056). A document is dirty when the operations applied to it
differ from the count at its last save; the history is bounded (1000 steps); a failing undo or redo clears it and keeps the
documents dirty. Entities made by tools get random UUIDs and never draw from the world's generator.

**D-055 Partial edits merge into structs (T06).** `component.set`, `bulk.set`, CSV import and, later, Lua table assignment
start from the current value: a struct (also inside an array of structs, element i into element i) changes the members it
names and keeps the others; vectors and other arrays are replaced whole; elements beyond the current array start from the
struct's defaults. Loading files and prefabs still starts from defaults (`FieldValueMergeFromJson` vs. `FieldValueFromJson`).

**D-056 Comments (T06).** A thread is `<Project>/Comments/<id>.json` (format version 1: `Id` `"0x"` + 16 hex digits,
`Target`, `Author`, `Status` `Open`/`Resolved`, `Created`/`Updated` and message timestamps in UTC ISO-8601 from the wall
clock, `Messages`), written whenever it changes. Authors are 1 to 128 and messages 1 to 16384 bytes of valid UTF-8; targets
are validated per kind. Target kinds and statuses are PascalCase like the other file formats (`Entity`, `Component`,
`Asset`, `File`, `Feature`, `Position`; `Open`/`Resolved`); this replaces the lower-case spelling of D-052. Files that are not
valid threads are reported and never rewritten. The folder is not scanned for
assets and is never exported. `GAMBIT_AUTHOR` names the author on the command line; dry runs keep threads in memory.

**D-057 Struct infos belong to the registry (T06).** `FieldAttributes::Struct` is a non-owning pointer to a `StructInfo`
that the `TypeRegistry` owns and outlives, so a struct can hold a `std::vector` of itself (blend trees) without a reference
cycle that would never be freed.

**D-048 Image-based lighting (T09, details D-033).** Diffuse irradiance is SH9, projected on the CPU when the `.hdr`
loads (9 constants in the frame buffer, no second cubemap; ringing: D-066). The specular cube (RGBA16F, `CubeSize`
texels, default 512) has up to 6 GGX-prefiltered levels for perceptual roughness level/(levels-1), sampled 64 times per
texel in the first and four times as often in each following one (at most 4096). The BRDF table is integrated by
sampling visible normals in a fragment pass (RG16F storage images are optional in Vulkan). Image-based light
compensates the energy lost to multiple scattering, and so do punctual and directional lights (D-065), so a rough metal
does not change its look with the kind of light. An environment value of 1 is `Intensity` cd/m² (default 10000). One
`Environment` component applies per scene: the active entity with the smallest UUID; a component without an asset gets
the project default or the built-in sky; a scene without a component gets the project default, and without that no
environment. An environment that cannot be loaded is reported and replaced by the built-in sky. Environment values are
clamped to 0..65504.

**D-049 Post chain (T09).** Order: exposure, bloom, white balance, saturation, contrast, tonemapping, sRGB
encoding. Bloom is threshold-free (13-tap downsamples, 3x3 tent upsamples, all levels weighted equally, mixed in by
`BloomIntensity`). Auto exposure is a GPU histogram and GPU adaptation (no readback); it is presentation only and never
enters the simulation or its hash. It starts afresh for a new view, after a scene load and when the view's camera is
teleported (`RenderExtractionSystem::Snap`). `PostProcess` on a camera applies to it, on an entity without a camera to
all others; a camera's own replaces the global one as a whole. `Tonemapper` gained `AgX`, `Reinhard` and `None`. The
scene passes write at most 65504 (what a half float holds) and black for NaN; later passes read infinity as 65504. The
renderer bounds every setting to its field's range and takes the default for what is not a number.

**D-065 Energy-conserving surfaces (T09 review, extends D-048).** With A and B of the BRDF table and E = A + B, the
specular lobe of every light is scaled by `1 + F0 * (1 / E - 1)` (Turquin 2019, as Filament). Image-based light gets the
same amount for its extra bounces, taken from the diffuse irradiance rather than the reflection (Fdez-Aguera's
split; his own tint differed from the lights' by up to a quarter on rough gold). Diffuse light is scaled by what the
dielectric layer (F0 = 0.04) lets through, `1 - (0.04 * A + B) * (1 + 0.04 * (1 / E - 1))`, for all lights: before, white
plastic returned up to 125 % under lamps, and half-metallic white 63 to 80 % under a sky. White metal and white
dielectrics now return all light at every roughness and angle; a white of metalness 0.5 loses up to 16 % at roughness 1,
because F0 is mixed before the lobe is compensated.

**D-066 SH9 irradiance does not ring (T09 review, extends D-048).** Three bands around a sun that gives many times the
light of the sky go negative on the shaded side, which renders black. `RemoveRinging` fades bands 1 and 2 towards the
weights 0.75 and 0.4 (the kernel `3/16 (1 + cos)^2`, never negative) just until no direction of any channel is below a
quarter of the least value that kernel gives; all channels fade alike, and the average never changes. Environments that
do not ring stay as projected (the built-in sky and `venice_sunset_1k`; `studio_small_03_1k` fades by a quarter). The
fade costs a sun of 40 times the sky's light 8 % on its lit side (2 % below the true irradiance, as the projection is 6 %
too bright there) and a sun in a black sky 18 % (13 % below): such a sun belongs into a
`DirectionalLight` anyway, which also casts shadows.

**D-067 New scenes can be seen (T09 review).** Without an `Environment` component and a project default nothing lights
a scene from all around (D-048), so `project.new` and `scene.new` start with a camera, a sun (`DirectionalLight`) and an
`Environment` without an asset (the project's default or the built-in sky). `template: "Empty"` leaves them out, for
scenes of UI or data and for scripts that build everything. `Project::New` never changes a start scene that exists.

**D-068 `ClearColor` is a display color (decided for T10).** A camera's `ClearColor` looks the same at every exposure,
fixed or automatic, because it is chosen by eye as a background and not measured as light. It is written into the HDR
target divided by the exposure in effect, and pixels that show it are left out of the auto-exposure histogram; a visible
sky is light and is metered. Two limits of T09 are accepted: rough half-metals lose up to 16 % (D-065; such texels are
mostly filtered edges), and the `EXPOSURE` line of `.hdr` files is ignored (`Environment.Intensity` sets the scale).

**D-058 Shadow and occlusion settings (T10, extends D-032).** `Rendering.Shadows` and `Rendering.AmbientOcclusion` in
the project are the defaults of every scene. A `RenderSettings` component (the active entity with the smallest UUID)
replaces them as a whole, not field by field, and adds a debug view (`Cascades`, `ShadowMap`, `Normals`,
`AmbientOcclusion`), which `RenderView::DebugView` may override. Shadows and occlusion are on by default. The renderer
bounds every value, so no content can make it allocate without limit or divide by zero.

**D-059 Shadow maps (T10).** One sun casts: the brightest directional light with `CastShadows`, `ShadowFilter` PCF
(radius `ShadowSoftness` in world units) or PCSS (`LightAngularDiameter`, degrees). It has 1 to 4 cascades (practical
split scheme), each a square around the bounding sphere of its slice of the view, so that its texel size does not change
when the camera turns, and its centre moves in whole texels. Point and spot lights use perspective maps with reversed
depth `near / distance` in one `D32` array, one layer for a spot and six for a point light; the budget
(`MaxLocalLights`, at most 8) goes by brightness / squared distance to the camera (ties: spot lights before point
lights, each by UUID), and a light
with nothing to cast within reach takes none. Casters are opaque and masked draws with `CastShadows`, two-sided. There
is no hardware depth bias and no comparison sampler (NVRHI fixes its comparison to `Less`): shaders compare gathered
texels, biases are in texels (constant, slope-scaled, normal offset), and each filter sample follows the receiver's
plane. Filters are a Vogel disk turned by interleaved gradient noise of the pixel (no history), at most 1/32 of a
cascade's side and 1/16 of a local map's (D-092 has the details of the filters and of the budget).

**D-069 Ambient occlusion (T10).** GTAO as fullscreen fragment passes over the depth prepass, whose view normals are
those of the mesh (not of the normal map), at full or half resolution, then a separable depth-aware blur (and a joint
bilateral upsample). It has no history. Samples less than about 3 degrees above the surface's tangent plane do not
occlude, so that flat surfaces give exactly 1. It dims the image-based diffuse and specular light of opaque and masked
surfaces (multiplied into the material's occlusion); direct light and blended surfaces take none.

**D-060 Lua runtime and sandbox (T11).** Lua 5.4 is compiled from source as C++ (D-091; `lua::lua`: the core and the
base, coroutine, math, string, table and utf8 libraries; no io, os, debug, package or `linit.c`).
`Gambit/Scripting/LuaUser.h`, included by `lua.h` through `LUA_USER_H` everywhere, fixes the string hash seed (`luai_makeseed`) and the `table.sort` pivot
(`l_randomizePivot`) and routes the `^` operator through `DMath::Pow`. The sandbox removes `dofile`, `loadfile`,
`collectgarbage` and `string.dump`; `load` takes text strings only; `print`/`warn` go to the client log with the location;
`setmetatable` refuses `__gc` and `__mode` (finalizers and weak tables depend on the collector); the math library's
transcendental functions are DMath and `math.random`/`math.randomseed` use the world's `Random` (a seed is required).
After loading, the globals are frozen: `_G` keeps its identity (closures hold it as `_ENV`) but its entries move to a
backing table behind `__index`/`__newindex`/`__pairs`, `rawset(_G, ...)` is refused and the metatable is protected.
Scripts get a table of globals of their own; sol2's `sol.*` globals stay in the one it uses (D-064). Bindings report bad input by throwing C++ exceptions, which sol2 catches at its
trampolines and raises as Lua errors prefixed with the calling script line. Lua's own errors are C++ exceptions too
(D-091), so a binding's locals are destroyed when one passes through it; a bound function must not be `noexcept`.
Every call from the engine into Lua is a `lua_pcall` with a message handler (location + traceback) and limits: a memory
cap enforced by the allocator while script calls run (engine-side work on the state never fails for memory) and an
instruction watchdog per outermost call (a count hook every 1000 instructions, every instruction once tripped so `pcall`
cannot swallow it), which also counts work done in C (D-064). sol2 runs with `SOL_ALL_SAFETIES_ON` in every configuration (D-138). The engine Lua library (`Gambit/Lua/*.lua`) is embedded at
build time like the shaders; each module is `require("Gambit.<Name>")` and also the global `<Name>`.

**D-062 Scripts in the hosts (T11).** `EditorContext` (every host) runs the project's scripts in schema mode when a
project is made current, before any scene is loaded, and unregisters the components that load registered when the
project is closed. A script that fails does not stop the project from opening (the errors are kept, shown by
`project.info`), and scenes that lose data this way cannot be saved (D-053). Every simulation world gets a script engine
of its own (`AttachProjectScripts`); there a script that fails to load fails the start. A component declaration changed
on disk while the project is open is refused as a different schema until the project is reopened. `sim.run` succeeds
when a script fails at run time and reports `scriptErrors` and `loadedScenes`.

**D-063 Reloading script schemas (planned for T20, extends D-062).** `project.reload-scripts` is the only way a changed
component declaration takes effect while a project is open; the editor runs it before entering play mode and when a
script file changes outside play mode. It loads the scripts into a new schema engine first and changes nothing when one
fails to load (the previous schemas stay, the errors are reported). Otherwise it writes the open scene to memory,
swaps the registered script components and reads the scene back: new fields get their defaults, and values of removed or
retyped fields are dropped and reported. If values would be dropped, the command refuses and lists them unless called
with `force`. Undo history that refers to a changed component is cleared. A running simulation world keeps the schemas
and the engine it started with.

**D-064 The script sandbox holds against hostile scripts (T11 review, extends D-060 and D-091).** Scripts come with mods
and shared projects, so no script may end the process, hang it, exceed its memory, or read something that differs
between runs.
- *Lua is patched.* `ThirdParty/patches/lua.patch` is applied by CMake to a copy of the sources in the build directory
  (`gambit_patched_sources`); the submodule stays untouched, and configuring fails when the patch no longer applies. The
  patch only does what `LuaUser.h` cannot: the hooks below, and the determinism items.
- *The watchdog counts work.* One unit is one VM instruction. Library functions that loop in C (`string.rep`, patterns,
  `table.move`, `sort`, `concat`, ...), allocations, copies, compilation, raised errors and yields report units, and so do
  the engine's functions whose cost depends on the world or on their arguments (`CountScriptWork`; reading a string from
  Lua counts by itself, through a `lua_tolstring` macro).
  `ScriptLimits::InstructionsPerCall` is the budget for all of it. The watchdog also runs inside message handlers and
  `__close` metamethods (Lua turns hooks off while one raises; the patch keeps them on).
- *The memory cap never fails in a `noexcept` function.* sol2 takes references and stack space and words its type errors
  in those, so `luaL_ref`, `luaL_checkstack` and `lua_pushfstring` of engine code are exempt from the cap (macros in
  `LuaUser.h`). What they add still counts, so the script fails at its next allocation; no number of references is
  reserved.
- *A world can be full.* It holds `World::MaxEntities` (one million) entities, because EnTT ends the process when its 20-bit
  index runs out. Creating more is an error, which `World:Spawn` and `World:Instantiate` raise. The memory cap covers the
  Lua state only: what a script stores in components is bounded per call by its work, and over time by nothing else.
  That is accepted: world data belongs to the game, engine systems can grow it the same way, and a budget per world
  would need every component write counted. So a script that keeps growing its components can
  still exhaust the machine's memory over many ticks, as a leak in the engine would.
- *The engine's types are sealed.* Assigning to a type (`Vec3.Dot = f`) is an error, `getmetatable` of an engine value is
  `false`, and a value whose `__gc` a script called is a "destroyed" value that no function accepts.
- *Nothing depends on addresses or the collector.* Objects carry a serial number, which hashes them as table keys (so
  `next` visits them in the same order in every run); `tostring` prints "(address hidden)" and `string.format("%p")` is an
  error; tables never become weak, not even when `__mode` is set after `setmetatable`. Script calls run in the "C" locale
  (`ScopedClassicLocale`), whatever the process has, and every NaN prints as "nan".
- *Recursion ends in Lua's "stack overflow".* Lua allows 200 nested calls through C++, which need up to 2 MB of native
  stack in a debug build; the executables have 8 MB on every platform.

## Process

**D-090 Checkpointed delivery.** The dev container is ephemeral and unpushed work has been lost, so: tasks run one
at a time on the feature branch; the implementer self-reviews (code-review skill) and pushes every green checkpoint
at once; the independent review follows on the pushed commits and lands as `<ID> review:` commits. ROADMAP status
is `review` after implementation and `done` only after the independent review. The feature branch stays green at
every pushed commit; nothing reaches `main` without the full review.

**D-091 Lua is compiled as C++.** Lua reports errors with `longjmp` when built as C, which skips the destructors of
every C++ frame between the error and the protected call (undefined behaviour, leaks); that includes the memory cap
failing inside a binding. The `lua` target therefore compiles the Lua sources as C++, so an error is an exception and
unwinds normally. sol2 is configured to match (C++ Lua; its trampolines translate `std::exception` into Lua errors but
let Lua's own exception pass, so no `catch (...)` may sit between a binding and the protected call). A test proves that
a binding's locals are destroyed when a Lua error or the memory cap passes through it. sol2 creates registry references
in `noexcept` constructors, where an error would end the process, so taking one is exempt from the memory cap (D-064;
the 4096 slots reserved for it at first were not enough for a script that declares many systems).

**D-061 Script core API conventions (T11).** `Input` functions raise for an action or a `Key`/`MouseButton`/
`GamepadButton`/`GamepadAxis` constant that does not exist (a typo must not read as "never pressed"); gamepads are
numbered 1 to 4, nil means any. `Debug.Draw*` draws into the world's `RenderExtractionSystem` list, or into a list of
the script engine when the world has none (headless), which `ScriptRuntime` ages; debug shapes are not simulation state.
`StateMachine` keeps the current state in a string field of a component. `World:LoadScene` replaces the entities of
the running world (same Lua state, tick, time and random generator; `OnCreate` does not run again) in a system at the
end of `LateUpdate`, so the Transform and PreRender phases of that tick see the new scene. `World:Events(name)` returns
the previous tick's events (D-017) as fresh plain tables; a C++ event type is readable once its struct is registered as
a world event (`RegisterWorldEvent`), and scripts cannot emit under its name; an emit without payload carries an empty
table. Lua reaches assets (`Instantiate`, `LoadScene`, `Data`) by project path or handle through the engine's
`AssetManager`.

**D-092 Shadow filters and the budget's edge (T10 review, extends D-059).** (a) A cascade's depths reach up to the part of
each caster that lies above its map, not to the caster's whole bounds: a ground of kilometres would otherwise take the
precision of `D16` maps and the aim of the PCSS blocker search. `D16` maps add one step of depth to the bias. (b) A
filter follows the receiver's plane without limit, down to grazing light; samples beside a map are left out of the
average instead of counting as lit, which would light the shadows at a spot light's cone. (c) The blocker search of a
point or spot light is as wide as the penumbra of its nearest caster (from the bounds; at least that of a caster half
way), so penumbrae of casters near the light are not cut off. Local maps start 1 mm from the light at any range. (d) A
light's rank in the budget also counts how far its sphere reaches into the view, and its shadow shows by how much it
leads the best light left out: none when level, all of it from 1.2 times on. So no shadow appears or vanishes at once,
without any state from frame to frame; the price is that lights that tie for the last place all go without. The maps of
a point light that no place in the view looks up are not drawn. (e) Maps are kept per size and format, so that scenes
with other settings that take turns (an editor's viewport and its previews) do not make them again each time, and are
released after 120 renders without use.

**D-093 Occlusion at any scale (T10 review, extends D-069).** The occlusion radius is in world units at any distance: it
has no limit in pixels (a limit of 256 made corners fade as the camera came near, sooner at higher resolutions). In an
orthographic view the filters tell surfaces apart by a share of the height it shows, not of the distance to the camera,
which means nothing there. The occlusion targets hold half floats, so in a perspective view depths beyond 65 km count as
that.

**D-094 Lua test model (T12, extends D-041).** Tests are declared with `Test` in any script or in `Tests/*.lua`
(recursively). `Tests/` is loaded after `Scripts/`, only by the test runner; `require` resolves below `Scripts/` there
too. Components that only `Tests/` declare are unregistered when the run ends. Every test gets a fresh Lua state and a
fresh world, started like every simulation (`EditorContext::CreateSimulationWorld`) from its `Scene` (default: empty)
and `Seed` (default: the project's `DefaultSeed`, not the scene's, so that a test's randomness is stated in one place).
A script that does not load, or no matching test, fails the run. The export (T23) must make `Test` a no-op and leave
`Tests/` out of the packs; no build configuration does that itself, because `gambit test` works in every configuration.

**D-095 Test runner limits and results (T12, extends D-064).** The test's own call and every system call of a tick have
their own instruction budget; all calls of one test together may do 100 times one budget, and a test may run `Timeout`
ticks (default 3600, at most 1,000,000). Running out, the watchdog and `t:Skip` stop a test so that `pcall` cannot keep it
running. The simulation is advanced only from the test's own function: not from a system and not from a coroutine.
A failed expectation is `failed`, any script error (of the test, a system or a callback) is `error`. Actions are driven
through the first binding that yields the wanted value in an `InputState`, so tests read them exactly like players'
input; a value that no binding can produce is an error. Determinism is checked by running a test a second time and
comparing the state hash after every tick and after the test's last statement. Messages (50), log lines (64 KiB) and
message length are bounded. Wall-clock time is only reported.

**D-096 Test and API commands (T12, extends D-051 and D-053).** `test.list`, `test.run`, `api.stubs` and `api.docs` are
commands without `writes-files`: they return data, and the CLI (`gambit test`, `api-stubs`, `api-docs`) writes the files.
A failed `CommandResult` may carry data (a test run that failed says what failed). The stubs and `docs/api/Lua.md` are
generated from the `ApiRegistry` and `TypeRegistry` alone, byte-identical on every platform; a test compares the
committed reference. An existing `.luarc.json` that differs is kept.

**D-097 Data that a load leaves out fails a test (T12 review, extends D-017 and D-094).** Scenes and prefabs load past
what they cannot read, for the editor's sake. A test that loses data this way in its `Scene`, or in a scene or prefab
that it loads or instantiates, fails with the load messages, because a test that silently runs on half a scene proves
nothing. `sim.run` reports the same loss as warnings. The `ScriptEngine` collects the losses of its simulation
(`ReportDataLoss`), and assets keep their load warnings, so a cached prefab reports them again. The asset cache reads
scenes and prefabs again when component types were added or removed since, because what is unreadable depends on them.

**D-098 What a test runs and what it proves (T12 review, changes D-095; confirmed).** Systems that a file below `Tests/` declares run
only in the tests of that file; all files are loaded into every test, and a system of one would change the others. Asking
for a tick where none can run (in a system, a coroutine or `OnDestroy`) is an error that `pcall` cannot catch. `OnDestroy`
belongs to the test: its errors and expectations count. The replay check compares the outcome and the log too, which
shows differences in script locals that no hash covers. A test that passed without checking anything passes, and the
summary counts it ("without an expectation"): smoke tests are legitimate, but nobody should mistake them for more.
A tick costs a test work of its own, by the number of entities, and so do the functions of `t`; hashing for the replay
check costs none, so that the check cannot make a test run out of work. The human summary shows the first 10 messages and
20 log lines of a test, errors first; the JSON and JUnit forms have all that was recorded.

**D-099 Modules describe themselves to the stubs (T12 review, extends D-096; confirmed).** An `ApiEntry` carries what its signature
cannot say to the editor: annotations of its class, the values of a table of codes, or a declaration with generics. The
generator knows no module by name. The tables that scripts write (`TestDefinition`, `SystemDefinition`) are documented
types, which gives `t`, `world` and `dt` their types. A module adds helpers to `t` with `AddTestMethod` from its own
binder.

**D-100 The components are the truth of physics (extends D-040).** A `RigidBodyComponent` has one `LinearVelocity` and one
`AngularVelocity`: the authored value is the starting value and the simulation keeps it current; there are no separate
`Initial...` fields. `PhysicsSystem` remembers what it last wrote. A `Transform`, a velocity or any other field that differs
from that was edited by gameplay and is applied before the step: a dynamic body is teleported, a kinematic one is moved
with the velocity that takes it there in one tick, a static one is placed. Shape changes rebuild the body, all other
fields change it in place. Lua and C++ helpers such as `Physics.SetVelocity` write the component; only forces and impulses,
which are not state, go through the `PhysicsCommands` queue. Scale is baked into the shapes: boxes, hulls and meshes per
axis, spheres by the largest axis, capsules and cylinders by the larger of X and Z and by Y.

**D-101 Physics state belongs to the World's copy (extends D-011).** A copied world continues bit-identically, so the state
that components do not show (contact cache with its warm-start impulses, sleep timers, character contacts, the touching pairs
behind Enter and Exit) is copied with it. Jolt restores a state only onto the same body IDs, therefore the engine assigns
body, constraint priority and character IDs itself, by the lowest free index in a deterministic order, never from Jolt's free
list or its global counters. Bodies that appear in the same tick are created in the order of their UUIDs. Capacities (bodies,
pairs, contacts) are project settings; exceeding one is an error that names the setting, because what Jolt drops then
depends on thread timing. The number of worker threads is a setting of the host and never changes a result.
*T13 review:* Jolt's broad phase trees cannot be copied, and what they answer depends on their history (the order of the
hits, and boxes that still hold the way of the last step). What decides something, which is whom a change wakes and what a
character or a query meets, therefore asks `ExactBroadPhase`, which goes by the bodies' own bounds and their index. What
physics remembers of the components it read (`BodySources`) is a cache and is not copied.

**D-102 Contact events speak of entities.** `CollisionEnter`, `CollisionStay`, `CollisionExit`, `TriggerEnter` and
`TriggerExit` are per pair of body entities, however many sub-shapes touch: Enter with the first contact, Exit after the
last. Jolt also reports contacts as removed when a body falls asleep; that is no Exit, and waking up is no Enter. Destroying
or disabling an entity, or removing its body or colliders, ends its contacts with an Exit that carries its UUID. The listener
runs on worker threads and only collects; the system sorts by the UUIDs and emits after the step.

**D-103 Queries and characters.** Queries see the bodies as the last Physics phase left them; the bodies of a world exist
before its first system runs, so the first tick's ray hits the authored level. Results are sorted by distance, then UUID;
a query hits a body once unless it asks for all. A `CharacterVirtual` is no body, so characters get an inner kinematic body:
rays, sensors, other bodies and other characters notice them.

**D-104 Jolt is built for SSE4.2 on x86-64.** Every CPU that current systems support has it, while an AVX2 build crashes on
others. `JPH_CROSS_PLATFORM_DETERMINISTIC` makes the results independent of the instruction set, so this only costs speed.

**D-105 Which colliders make a body (confirmed).** A collider belongs to the nearest entity, itself included, that has a `RigidBody` or
a `CharacterController`; with neither above it, it is a static body of its own with a `RigidBody`'s default values, so a
level needs no `RigidBody`. Colliders under a character are ignored (it has its capsule). Content that cannot be simulated
(sizes, transforms, hulls, missing meshes, a `RigidBody` without colliders) is reported once with the entity's name and
makes no body; values out of range are clamped or replaced by their default. A dynamic body with a mesh collider or with
every axis locked is simulated as kinematic.

**D-106 Contact event payloads (confirmed).** `EntityA` is the sensor of a trigger pair, otherwise the smaller UUID; the normal points
from A to B. `Impulse` is Jolt's estimate of what the contact takes this step (`EstimateCollisionResponse`: exact for two
bodies, not for a pile), 0 for triggers. `CollisionStay` is sent while a contact is awake; a sleeping pair sends nothing.

**D-107 Query details (extends D-103; confirmed).** Sensors are hit only when asked for. `RaycastAll` asks for all hits: a body with
several shapes, or a mesh, can appear more than once; `Raycast`, `ShapeCast` and `Overlap` report a body once. Ties in
distance go to the smaller UUID. A ray that starts inside a shape hits it at distance 0.

**D-108 Joints.** A joint sits on an entity with a body and connects it to `ConnectedEntity`, or to the world when that is
null; one of the two must be dynamic. `Anchor` and `Axis` are in the entity's space, `ConnectedAnchor` in the connected
entity's (the world's when null); the joint takes the poses the bodies have when it is made, and a `DistanceJoint` distance
of -1 is the distance then. Two bodies that a joint connects do not collide with each other unless the joint sets
`CollideConnected` (default false): a door hinged to its frame otherwise jams after a few centimetres. That ends when the
joint breaks or goes away; of several joints between two bodies every one must allow the collision, and sensors and
characters pass, too. A joint breaks when the force or torque its solver
applies in a step exceeds `BreakForce` or `BreakTorque` (0: never); `IsBroken` stays set until gameplay clears it, which
makes the joint anew.

**D-109 Character velocity (confirmed).** A character's up is +Y and its origin the middle of its capsule. Gameplay writes
`DesiredVelocity`: the horizontal part is walked on the ground and in the air, a positive Y jumps from the ground, and in a
world without gravity it is the velocity. `Velocity` is what the character did (a wall stops it) and carries its fall.

**D-110 World resources (extends D-022; confirmed).** State of a simulation that no component shows lives in an `IWorldResource` of
the `World`, which `World::Copy` clones and `BeginSimulation` resets. Physics is the first one.

**D-111 Forces have no limit, speeds have (T13 review, extends D-100; confirmed).** `PhysicsCommands` and the Lua functions take any
finite force, impulse or torque: large bodies need large ones. The commands of a tick are summed per body in double
precision, so opposite ones cancel whatever their size, and the change of speed that comes of the sum is limited to
1e6 m/s before Jolt clamps the speed itself to 500 m/s. Jolt's clamp alone is not enough: above 1.8e19 m/s its square
overflows, and the body would stop, or get a speed that is no number. What pushes along a locked axis is left out.

**D-112 Joints of child entities (T13 review, extends D-108; confirmed).** An entity has at most one joint of each kind, but a chunk of
a wall is glued to several others. A joint therefore belongs to the body of its entity or, when the entity has none, to
that of the nearest entity above it (the rule that colliders follow, D-105), and `ConnectedEntity` is read the same way.
Child entities thus carry any number of joints for one body, each with an anchor of its own; `JointBroken` names the child.

**D-113 Content that cannot be simulated fails a test (T13 review, extends D-097 and D-109; confirmed).** A collider of no size, a body
without a shape, a joint without its other end or a capacity that overflows was only a line in the log: `sim.run` and
`gambit test` ended green while a wall was missing. That is the same loss as data that a load leaves out, so it is treated
alike: `IWorldResource::GetProblems` names it, `sim.run` lists it as warnings and a test fails on it, whatever it checked.
Overflowing capacities belong here because what Jolt then drops depends on thread timing (D-101). The first 100 problems
of a world count, each once per entity. A joint whose other end was there and went away, or is disabled, is no problem:
play does that.

**D-114 A character has its own share of gravity (T13 review, extends D-109; confirmed).** `CharacterController.GravityFactor` scales the
world's gravity for one character. At 0 it follows all of `DesiredVelocity`, as in a world without gravity: climbing,
mantling, ladders and flying are then plain Lua. Without it a script would have to add back each tick what gravity takes.
Everything else that parkour needs (T27) can be written in Lua: coyote time and buffered jumps with `Velocity.y`, wall jumps
with `DesiredVelocity`, vaults with shape casts, a slide or crouch by changing `Height`. A character that leaves a moving
platform does not keep the platform's velocity; gameplay that wants it adds it to `DesiredVelocity`.

**D-115 Small and thin bodies (T13 review, extends D-105; confirmed).** The smallest half extent stays 1 mm: a playing card at its real
size (0.3 mm thick) is refused with an error. Size is not what makes a stack hold, though. Gravity moves a body 2.7 mm per
tick at 60 Hz, almost the thickness of a poker chip, and with one collision step a stack of thin things sinks into itself
silently. Measured, 20 chips (66 mm) and 7 cards (2.1 mm), heights in mm at real size after 10 s:

| World | 1 step | 4 steps | 8 steps |
|---|---|---|---|
| chips, real size | 22 | 28 | 64 |
| chips, size and gravity x10 | 21 | 55 | 64 |
| cards, size and gravity x10 | 0.5 | 1.5 | 1.9 |
| cards, size x10, normal gravity (falls slower) | 1.2 | 2.0 | 2.1 |

Over 80 such runs one number decides: the thickness divided by the number of bodies in the stack and by what gravity moves
a body in a collision step. From 2 on a stack keeps nine tenths of its height, from 4 on 97 %.

A tabletop game (T28) therefore builds its table ten times as large, multiplies `Physics.Gravity` by ten and sets
`Physics.CollisionSteps` to 8. A deck is one body, not 52: even so its cards would sink to half its height.

**D-116 Skeletons are assets, joints are no entities (extends D-042).** A model's joints live in its `Skeleton` sub-asset; the
imported prefab has one entity with `Animator` for the skeleton and one per skinned mesh that names it. A character thus
costs a few entities, not a hundred. Props follow joints with `BoneAttachment`. As glTF asks, the node transform of a skinned
mesh is ignored: skinned vertices are in the space of the entity that has the `Animator`. Nodes that no skin uses are
entities, and clips animate their `Transform`. A vertex keeps its four largest influences, normalized; a skeleton has at
most 1024 joints. Both limits are import warnings.

**D-117 Order of a pose.** In the `Animation` phase: (1) time advances and events are collected, (2) layers are sampled and
blended from the first to the last, (3) overrides by gameplay, (4) IK (T15). `BoneAttachment`s are placed right before the
`Transform` system, so they follow the final pose. An override (`SetJointLocal`) counts for one tick and does not depend on
when it is made: before the `Animation` phase it waits for the sampled pose, after it (in `LateUpdate`) it changes the pose at
once. Reading a pose before the `Animation` phase gives the last tick's. The pose is state of the simulation and hashed;
model-space matrices, palettes and the previous pose for interpolation are derived.

**D-118 Time of animations.** Times are kept in seconds within the clip, advanced by the tick, and wrap by subtraction, so a
loop never loses precision. An event fires when time passes over it, forwards or backwards, exactly once per pass, also
when a tick covers several loops; `SetTime` jumps and fires nothing. An event at the end of a looping clip and one at its start
are different events. Layers of weight 0 advance and fire no events. Crossfades interpolate between two running clips; a
new crossfade during a crossfade starts from the pose that is visible then, without a jump.

**D-119 Tweens run before physics.** `TweenSystem` runs in `PrePhysics`: a tweened kinematic platform moves, and carries, in
the same tick (D-100). One `Tween` component holds any number of tracks (field path, from, to, duration, delay, easing,
loop or ping-pong), a new tween of the same field replaces the old one, and the last tick writes `To` exactly.
`TweenFinished` is a world event. Rotations use slerp. A path that does not exist or a type that cannot be interpolated is
an error where the tween is made. Clips that move entities write `Transform` in the `Animation` phase, so bodies follow them
one tick later.

**D-120 Skinned bounds and root motion.** Import stores for each joint the box of the vertices it moves; the bounds of a
skinned draw are the union of these boxes under the pose: tight enough, never too small, and cheap. Normals are skinned with
the cofactor matrix, so non-uniform scale is right. Root motion: `Ignore` keeps it in the pose, `Extract` takes it out of the
pose and gives it to gameplay (D-124 names the fields) (a character controller must stay in charge of its own movement), and
`ApplyToTransform` moves the entity with it.

**D-121 Anti-aliasing is SMAA 1x.** Edges are smoothed in one pass over the tonemapped image, before UI and text. It needs no
history and no motion vectors, so a frame depends on nothing but its scene (golden tests, screenshots by agents), and it
works with the depth prepass and ambient occlusion as they are. MSAA would multiply the cost of both, TAA would blur
and depend on earlier frames. Pixel-perfect 2D views switch it off. Task T32.

**D-122 How glTF skins become skeletons (T14; confirmed).** A skeleton holds the joints of one or more skins (skins that share joints
or an anchor are one), closed over the nodes between a joint and the anchor, parents first. The anchor is the lowest node
above all of them that is neither a joint nor animated: the imported animator entity. Because skins of one skeleton may
bind the same joint differently, the inverse bind matrices are stored with each skinned mesh (the skeleton keeps those of
its first skin), and a mesh drawn with two skins is imported once per skin. Nodes below a joint (props, rigid meshes) hang
under a generated entity that follows the joint with `BoneAttachment`. Clip events come from the animation's
`extras.Events` and from the sidecar `<model>.ganim`.

**D-123 How layers blend (T14; confirmed).** A clip only says something about what it has curves for (its coverage). Override layers
move the pose below towards their values by weight × mask × coverage; additive layers add the difference from the clip's
first frame. A crossfade interpolates coverage and weights values by it, so a joint that only one of the two clips moves
keeps that clip's value. Rotations take the shorter arc from a canonical sign, so `q` and `-q` give the same pose. A bone
mask is part of its layer (`Include`, `Exclude`, `Weights` of joint names, inherited down the hierarchy); there is no
separate mask asset. Clips bind to joints by name, so one rig's clips play on another with the same names.

**D-124 Root motion (T14; confirmed).** Root motion is what the root motion joint does over the ground: its horizontal position and
turn about the vertical, in the animator's space against the rest pose (joints above it count with their rest pose).
Height and tilt stay in the pose. `Extract` puts the tick's movement in `Pose.RootMotionTranslation` and
`RootMotionRotation`; `ApplyToTransform` adds it to the animator's `Transform`. Layers blend their movement like their
poses; additive layers move nothing, and the frozen side of an interrupted crossfade stands still.

**D-125 The animator in the simulation (T14; confirmed).** What no component shows (what a layer played in the last tick, the frozen
pose of an interrupted crossfade, pending overrides, the transforms of clip-moved entities before the first clip moved
them) is the `AnimationWorld` resource, copied with the world. Changing `Layers[i].Clip` starts the clip, so its event at
the start fires; setting `Time` jumps and fires nothing. In edit mode poses are previewed from the components alone:
times stand still and no entity is moved.

**D-126 Skinned draws (T14; confirmed).** Skinned meshes have their own vertex shader variants and input layouts, so unskinned
drawing is as it was. All joint matrices of a frame are one structured buffer that grows by doubling; a draw carries its
offset in the push constants and meshes of one animator share their matrices. A skinned mesh without a pose (a model drawn
whole by a `MeshRenderer`, or an animator of another skeleton) is drawn in its skeleton's rest pose.

**D-127 What tweens accept (T14; confirmed).** A track's path is `Component.Field`, further into structs, array elements (numbered
from 1) and one part of a vector or color; the value is a number, integer (rounded), vector, color or rotation. Internal
components, read-only fields and the `Tween` component itself are refused. A tween that cannot be is an error where it
is made; one edited into that state is reported like other animation problems (D-113) and dropped. A `Loop` or
`PingPong` tween never finishes and needs a duration.

**D-128 What a clip holds of an entity (T14 review; confirmed; extends D-123 to entities).** A clip that moves an entity holds only
the channels (translation, rotation, scale) it has curves for, and only while a layer with weight plays it; the others
stay with gameplay, physics and tweens. Blending starts from the value a channel had when it was taken, and the channel
goes back to that value when nothing holds it any more, at once or at the end of the fade, exactly as a joint goes back to the
rest pose. To leave an entity where a clip has put it, let the clip end without looping instead of stopping it.

**D-129 No argument of a script is dropped (T14 review; confirmed).** Lua and sol2 ignore arguments that a function does not take, so
`Tween(e, path, to, 0, "Linear", { Mode = "Loop" })` ran without its loop. Every function and method of the engine's API now
refuses more arguments than its documented signature has ("Animation.Tween: takes at most 5 arguments, got 6"); a nil counts as
not given, and `...` takes any number. The limits are read from the `ApiRegistry`, so a new module gets them by documenting
its functions and making its types with `ScriptBindingContext::NewType`; the functions of the engine's Lua library check
themselves. Option tables refuse unknown keys. Lua's own library and functions of scripts behave as Lua does.

**D-130 A preview is not in the scene (T14 review; confirmed; extends D-125).** In edit mode, entities at joints follow the previewed
pose with their world transforms only; their `Transform` stays as authored. The previewed `Pose` is state of the edited world but
of no file, so `World::BeginSimulation` removes the components that files do not store: play from the editor and a run from
the file start alike.

**D-131 What a glTF file may ask for (T14 review; confirmed).** Accessors, meshes, skins, nodes and images can be referred to any number of
times, so a few kilobytes could ask for any amount of memory and time. The importer counts what it decodes against 256 MiB plus
64 times the size of the file and its buffers, and fails the import when that is spent; files of real tools stay far below. It
refuses impossible counts, offsets and strides before cgltf reads the file, and nodes nested more than 2048 deep or in a
circle. A node that a scene lists twice is imported once. Every step of the import takes time in proportion to the file. The
limits of what a file contains stay as they were: 1024 joints per skeleton (else its meshes are not skinned, with a warning).

**D-132 What an animator costs (T14 review; confirmed).** A pose is state of the simulation: gameplay reads it, events and root motion
come from it and the hash covers it, so it is made in every tick whether a camera sees the character or not, and also when its
clips stand still. What does not show is not computed: a layer of weight 0 only moves its time. Names of joints are
looked up once per clip and skeleton. A game that has far more characters than it needs to simulate disables those entities.

**D-133 Errors speak the language of the script (T33; confirmed; extends D-129).** An argument of a wrong type is reported
with the names a script author knows from the documentation: function, position, parameter, documented type, and what was
given ("World:Destroy: argument 1 ('entity') must be an Entity, got a string"). C++ or sol2 type names never reach a script,
an agent or a log. What is expected comes from the signature in the `ApiRegistry`, like the limits of D-129, so
the documentation of an argument cannot be wrong without a test noticing. The normal call pays next to nothing.

**D-134 Where anti-aliasing sits (T32; confirmed; extends D-121, D-058).** `Rendering.AntiAliasing` of the project is the default of every
scene, `RenderSettings.AntiAliasing` replaces it (with the rest of the component), and a `RenderView` may override both, which
is how pixel-perfect views (T17) and tests ask for `None`. The default is `SMAA`, in one quality (the reference's `High`): a second one is
a setting nobody can judge. The pass runs between tonemapping and debug lines, so lines, UI and text stay as they are drawn. A pixel
without an edge leaves the pass bit for bit as tonemapping made it, in every output format; with `None` the pass and its
targets do not exist. Golden tests that are about something else render with `None`.

**D-135 SMAA comes from the reference (T32; confirmed).** `ThirdParty/smaa` is a submodule of
<https://github.com/iryoku/smaa> at `71c806a838bd` (the last commit, past the tag `v2.8`; MIT). Its `SMAA.hlsl` is
included by the engine's GLSL through the reference's porting macros (`SMAA_CUSTOM_SL`), and its lookup textures are
compiled in from the C headers, so no vendored file is copied or edited. The submodule carries the reference's demo,
which is not built and makes it large (about 65 MB checked out).

**D-136 What anti-aliasing does beyond D-134 (T32; confirmed).** The debug view of the edges is
`RenderDebugView::Edges`; it is shown also where anti-aliasing is off, because it was asked for. The other debug views
are never anti-aliased. A target that is neither 8-bit RGBA/BGRA nor a float format is served through a 16-bit float
intermediate, so there the pixels without edges are not bit for bit those of `None`.

**D-137 A member that does not exist is an error (T33 review; confirmed; extends D-129, D-133).** Lua answers `nil` for a typo, and the
script goes on: `if entity.IsVald then` is never true, `e.Transform` fails one step later as "attempt to index a nil value". Reading
or calling a member that an engine type or an engine table (`Physics`, `Vec3`, `t`, `World`, ...) does not have raises an error that names
type and member, the closest existing name when one is close, and for an entity that components are read with `Get`. Tables of
scripts, component data given as tables and Lua's own library behave as Lua does. Only the miss costs time.

**D-138 Scripts do not depend on the build configuration (T33 review; confirmed).** What Debug refuses, Dist refuses, with the same message: a
game tested in one configuration must not behave differently in the one it ships in, nor may a replay. Checks that Dist
leaves out may only be checks of the engine itself (`GB_CORE_ASSERT`), never of what a script passes.

**D-139 IK (T15; confirmed; extends D-117).** Three components on the animator's entity, each with a list, because a character has two legs: `LookAt`
(aims a chain of joints), `ChainIK` (FABRIK), `TwoBoneIK` (analytic, with pole and soft limit). They run in this order after the overrides,
within a list from first to last, so hands and feet reach their targets after the body has moved. A target is an offset (position,
optionally rotation) in the space of `Target`, an entity; without one, in the world. It is evaluated for the current tick, not with
the last tick's world transforms: parents are followed on demand, and a target that hangs on a joint of the same character uses the pose
as solved so far. A character whose target hangs on another character is solved after it; in a circle the smallest UUID goes first.
Solvers write joint rotations only: lengths never change. Weight 0 leaves the pose bit for bit. FK is `SetJointLocal` (before IK)
or a change in `LateUpdate` (after it).

**D-140 Morph targets (T15; confirmed).** `MorphWeights` on the mesh's entity holds one weight per target; without it the mesh's default
weights apply. Clips hold the weights they have curves for, blended like joints (D-123, D-128); the others belong to gameplay
and tweens. Targets are stored sparsely (only the vertices they move) and count against the budget of D-131, with no other limit, so a shape
key per frame works. One compute pass per frame, before the shadow pass, writes the deformed streams of each drawn instance; every later
pass reads them as if they were the mesh, then skins them. Weights are interpolated between ticks like poses. Each target keeps the
box of its deltas, so the bounds of a deformed draw are cheap and never too small. The CPU keeps no deformed copy: physics does not see morphs.

**D-141 Vertex caches and baked cloth (T34; confirmed).** A `VertexCache` asset (`.gvcache`) holds positions and normals per frame: 16 bits per
axis within the bounds of the frame, octahedral normals, each frame compressed by itself, so any frame can be reached. The `VertexCache`
component (cache, time, speed, loop, playing) is simulation state like a layer (D-118). The compute pass of D-140 decodes and interpolates
two frames instead of the vertex shaders; tangents follow the turn of the normal. A mesh is deformed by a cache or by morph targets,
not both. The cloth baker is a command (`cloth.bake`, D-051): extended position-based dynamics at a fixed step with `DMath` and
`Random`, the same bytes on every run, vertices at one place welded, and an option that blends the end into the start for loops.
It does not handle collisions of the cloth with itself.

**D-142 What else a model brings (T34; confirmed).** Nodes whose names end in `_COL` (triangle mesh), `_CONVEXCOL`, `_BOXCOL`, `_SPHERECOL` or
`_CAPSULECOL` become colliders and are not drawn (`ImportColliders`, on: nobody uses these names by accident). Lights
(`KHR_lights_punctual`) and cameras are imported on request (`ImportLights`, `ImportCameras`, off: exporters add the ones of the default
scene). An imported camera is never the primary one.

**D-143 SMAA without predication (T32 review).** SMAA halves the error at edges of geometry and softens textures with hard edges, which
texture filtering has smoothed already (up to twice the error on a checkerboard of 5 pixels). The reference can raise its threshold where
depth shows no edge, but it only doubles it: edges as hard as those of a checkerboard or of text pass it all the same, while
soft shadow and highlight edges would lose their smoothing. So the filter stays as it is. Games full of printed surfaces draw them larger or
switch the filter off per project, scene or view (D-134). Reopened only by a look at real scenes on a real GPU (T28, T31).

**D-144 How IK behaves (T15; confirmed; extends D-139).** The solvers work in the parent space of the first joint of
their limb, so scales above it, also uneven and negative, do not cost accuracy; two-bone IK stays exact with uneven scales inside
the limb, FABRIK only gets near then. `Softness` is a share of the limb's length, a chain's `Tolerance` is in the animator's space,
angles in components are degrees (as with physics joints), and a cone of 180 or a hinge axis of zero is no limit. Of the joints
of a look-at the one furthest down the skeleton looks, the shares are relative (the turn is always complete up to `MaxAngle`), and
`Up` keeps the roll of the pose. A target entity that never existed is a problem (D-113); one that went away or is disabled is
none, and its element waits. A foot placement that keeps the lift of walk clips is D-146.

**D-145 How morph weights behave (T15; confirmed; extends D-140).** A mesh's targets have unique names; a file without
`extras.targetNames` gets `Target #0` and so on, and scripts count from 1. Instantiating a model gives every entity with such a
mesh a `MorphWeights` with the node's or the mesh's weights. Weight curves of a skinned mesh bind to the entity of that name
that the animator skins, wherever it is below or beside it. Like other entity values (D-128) weights are not previewed in edit
mode. A target's normal or tangent deltas are dropped when the mesh gets flat normals or new tangents, which they do not belong
to. Scripts may set any weight from -1e6 to 1e6. A model drawn whole by one `MeshRenderer` shows its default weights.

**D-146 Corrections relative to the pose (T15 review; confirmed; extends D-117, D-139).** Feet on uneven ground must keep what the clip does and add to
it, so a script needs to say "where the clip has it, plus this". Two additions: `Animation.OffsetJoint(entity, joint, { Translation?, Rotation? })`
moves and turns a joint in the animator's space, on top of its pose, for one tick, like the other overrides. A limb of `TwoBoneIK` with
`FromPose` takes the place its joint has in the pose as its target, plus `Offset` along the world's axes, and turns `Rotation` on top of the
joint's own; it needs no `Target`. The place is taken after layers and `SetJoint...` overrides but before `OffsetJoint` and IK: lowering
the hips does not lower the ground. So the order is layers, overrides, places for `FromPose`, offsets, look-at, chains, limbs. With it
the foot placement of FeatureTest works for a standing and a walking character: the ground's height below a foot, against the plane the
character stands on, is the foot's offset, and the lowest of them that of the hips.

**D-147 A look-at lets go of what passes behind (T15 review; confirmed; extends D-144).** Up to `MaxAngle` a look-at follows its target,
and beyond it stays at that angle, on the target's side. Exactly behind there is no side, and a target that passes there would
throw the head from one shoulder to the other in one tick. So from halfway between `MaxAngle` and straight back the head turns back
to where the pose looks, all the way for a target straight behind: every path of a target gives a path of the head without a jump.
A free `ChainIK` straightens gently over the last tenth of its length for the same reason; with limits its passes can still change
sides in a jump, as there may be several poses that fit.

**D-148 Details of corrections relative to the pose (T15 review; confirmed; extends D-146).** In the component a limb with `FromPose` uses
`Target.Position` as its `Offset` and `Target.Rotation` as its `Rotation`; a target entity besides it is a problem (D-113). A limb whose place has
not moved and that has no offset, pole or softness does not touch the pose, so it is the clip's bit for bit. `OffsetJoint` has
no scale, adds up in the order of the calls, turns a joint where it is, is not shown in edit mode (as other overrides) and, made in `LateUpdate`, changes the pose
at once. Offsets of all animators apply before any IK, so a target on another character sees that character with its offsets.
The foot placement example runs in `PostPhysics`: in `Update` the character has not been moved yet, and its feet would jump for a tick when it climbs a step.

**D-149 Limits of morphing (T15 review; confirmed; extends D-140, D-145).** A weight that is not finite counts as the mesh's own, so a script
that divides by zero does not make a face vanish. A mesh whose deltas (40 bytes each) or vertices do not fit into what the device shows a
shader of one buffer (`MaxStorageBufferRange`, 128 MB guaranteed) is drawn without its targets, with a warning. Splitting it over
several buffers waits until a project needs it.

**D-150 Details of colliders by name (T34; confirmed; extends D-142).** A number appended after a dot (`Crate_BOXCOL.001`,
as Blender makes names unique) does not count for the suffix. Box, sphere and capsule are fitted around the vertices in the
node's space; a capsule lies along the longest side of their box and is a sphere when nothing straight is left. A side of no
size gets 1 mm. A skinned node is no collider and stays drawn, with a warning. Lights with negative or endless numbers and
cameras that describe no view are left out, with a warning.

**D-151 Vertex cache format and playback (T34; confirmed; extends D-141).** Vertex i of a cache is source vertex i of the
mesh: the vertices of the file the mesh came from (glTF accessors in order), not those the importer splits for tangents or flat
normals, so that a pipeline can write caches without knowing the importer (`MeshData::SourceVertices`). A frame is 10 bytes per
vertex, stored as byte planes of differences, in one LZ4 block; all blocks are checked when the file is loaded, under the budget of
D-131. A looped cache of n frames lasts n frame times (the last goes on to the first), one that does not loop n - 1 and holds the
last. `Animation.PlayCache` adds the component, `StopCache` removes it; a cache that does not fit its mesh, on a model drawn whole or
on a mesh with morph targets is a problem (D-113), and with morph targets the cache is used.

**D-152 Cloth baking (T34; confirmed; extends D-141).** `cloth.bake` is a position-based solver with a fixed number
of small steps per frame: vertices welded by position, edges and quad diagonals as distance constraints, bending along
straight pairs of edges, a strain limit and tethers to the pins, colliders pushing vertices out (no self-collision, no
edge or face collision). It works in the space of the mesh. A loop blends its first quarter from what followed its end.
Long commands report progress through `EditorContext`, whose handler cancels by returning false (the command fails and
writes nothing). The same arguments give the same bytes on every platform (D-011, D-015).

**D-153 A closed loop keeps the cloth's size (T34 review; confirmed; extends D-152).** Blending two poses of a cloth point by point shrinks it where
they differ: the flag's edges are 4.6 % too short on average in the middle of the blend and a twentieth of them 20 %, which reads as breathing.
So the blended frames are projected back: edges to their lengths, pins and colliders as in the simulation, from the blended
pose, with an effect that fades in and out with the blend, so that neither end of it shows. No frame of a looped cache may differ from a
free one in how much its edges are compressed by more than a small, tested bound. (Done: each edge gets the length that is as far between its lengths
in the two poses as the blend is, which changes nothing at either end; first with all edges at once in the directions the blended pose has, since making
single edges longer crumples the cloth. Tested: the mean within 0.5 % and the shortest twentieth within 3 % of the free frames' shortest, and at most a
fifth more jerk from frame to frame than theirs. The flag: mean 0.954 to 0.995, shortest twentieth 0.80 to 0.91.)

**D-154 Shadow filters follow smooth surfaces (T34 review; confirmed; extends D-059, D-092).** A filter that follows the plane of the receiver's
triangle finds the neighbouring triangles in its way where the mesh is hollow: they stand above that plane, and every hollow of a smooth mesh
got dark lines along its edges, whichever side is seen and however it is animated. The mesh's normal says how the surface goes
on: half way between two triangles it is half way between theirs. So each sample is lifted towards the light by as much as a neighbour can stand
above the plane (twice the angle between the mesh's normal and the triangle's, plus half the curvature that the normal's derivatives give, at most three
times the sample's distance), and does not follow the triangle's plane below that of the mesh's normal. Flat and hard-edged surfaces have no
such angle and keep the filter of D-092. The price is a little light next to the foot of what stands on a strongly curved surface. The cause was in every
smooth mesh, so five more golden images changed: the lines on the pillow of `MorphedMeshes` are gone, and the terminators of the spheres (`RendererSphereGrid`,
`RendererSmaaOff`, `RendererSmaaOn`) and the joints of `SkinnedRigWalkWave` are smoother by a few hundred pixels at most.

**D-155 Colliders by name fit at the node's scale (T34 review; confirmed; changes D-150).** A proxy is often a cube that was scaled to size in the
tool. Fitted in the node's space alone, a cube scaled to a rail of 3 x 0.2 x 0.1 became a ball of radius 5.2. So sphere and capsule are fitted to the vertices
at the node's own scale and divided by what physics multiplies them with; the scales of its parents count as before (exact when they are even). The number
that makes a name unique may also follow without a dot (`Crate_BOXCOL1`, as Maya and Houdini append it): such a proxy was drawn instead of colliding.

**D-156 A bake has a bounded amount of work (T34 review; confirmed; extends D-152).** The limit on vertices times frames bounds a bake's memory, but a
warmup of a minute with 100 substeps on a large mesh passed every check and would have run for weeks. Vertices times frames (of the warmup and the loop too) times substeps are at most
2^31, some twenty minutes; more is refused before anything is simulated. Colliders and keys need unit rotations, and pins that hold no vertex are a
warning of `cloth.bake`: they are usually given in another unit or space than the mesh's.

**D-157 What sounds is simulation, how it sounds is presentation (T16; confirmed; replaces the playback part of D-043).** A script that asks a sound device
whether something still plays gets another answer on every machine. So playback is state like that of an animation layer (D-118): an `AudioSource`
has `Clip`, `Playing`, `Time`, `Loop`, `Pitch`, volumes and so on, its time advances with the tick by the clip's length, `AudioFinished` is a world
event, and all of it is hashed, copied and replayed. Sounds without an entity (`Audio.PlayOneShot`, music), fades and the bus volumes that scripts set
live in the `AudioWorld` resource (D-110); those started with `Persist` go on through `World:LoadScene`. After each tick the state is extracted like a
`RenderScene`, and the mixer follows it: starts, stops, moves and, when it is more than a tenth of a second off, seeks. The simulation runs the same
without a device, and nothing of the device (its volume, latency, loss) can be read by a script.

**D-158 The mixer (T16; confirmed).** miniaudio's engine and node graph, one group per bus: `Music`, `SFX`, `Voice` and `UI` under `Master`, which ends in a limiter, because a
sum of loud sounds must not clip. Volume and position changes are smoothed over a few milliseconds, starts and stops fade as briefly: no clicks. At
most `Audio.MaxVoices` (64) are mixed, chosen by priority and then loudness at the listener; the others go on silently in the simulation and come back
at the right place. The player's volumes are host settings multiplied on top, which scripts cannot see. The listener is the active
`AudioListener`, else the camera. The output is stereo at the device's rate. When there is no device, or it is lost, the game goes on and
tries again now and then.

**D-159 Sound can be rendered without a device (T16; confirmed; D-051).** The mixer can be pulled for samples instead of being driven by a device: tests
compare samples, and `sim.run` writes the sound of a run to a WAV file with a report (peak, loudness and clipping per second, voices started), so
an agent can check what a game sounds like. This rendering runs in step with the ticks and is the same on every run on a machine.

**D-160 Audio files (T16; confirmed).** WAV, FLAC and MP3 come with miniaudio; Ogg Vorbis is decoded by Xiph's libogg and libvorbis (BSD), not by `stb_vorbis`, whose
reported memory errors with damaged files are open. Clips are read through the VFS. Short ones are decoded when loaded, long ones (over ten
seconds, or by import setting) are streamed by miniaudio's own threads, which touch neither world nor assets other than through thread-safe reads.
Import settings: `Streaming`, `LoopStart`, `LoopEnd`, `Gain`. Damaged files, endless lengths and absurd rates are refused; decoded
sizes count against a budget as in D-131.

**D-161 miniaudio is patched (T16; confirmed; extends D-003, D-160).** dr_flac, part of miniaudio 0.11.25 (the latest
release), reads outside its buffers when a seek in a damaged FLAC stream leaves the header of one frame over the samples of
another; a test with random damage crashed on it. `ThirdParty/patches/miniaudio.patch` adds one check to the read, and
one to the seek, whose step could be computed as 0 by 0. A decoder of the engine also reads nothing more after a seek
that failed.

**D-162 Streams are decoded by the mixer's thread (T16; confirmed; changes D-160).** miniaudio's own streaming
belongs to its resource manager, which reads files itself and decodes on threads whose progress a caller cannot wait for:
a rendering would not give the same samples twice (D-159). A streamed clip instead keeps its compressed bytes (read
through the VFS when it is loaded) and each voice decodes it into a ring of 0.68 s: with a device on one thread of the
mixer, in pulled rendering inside `Render`. miniaudio is built without its resource manager.

**D-163 What the mixer takes from the simulation (T16; confirmed; extends D-157, D-158).** A voice jumps when it is
more than 0.1 s from the simulation's `Time`, measured without the Doppler effect: the effect changes the pitch that is
heard, not where the sound is, so a source that moves would otherwise jump again and again; over a long approach the
heard place drifts from `Time` until the sound starts anew. Voices go to the sounds by priority (higher first), then
loudness, and a sound that has one keeps it against one up to 10 % louder. The limiter has no look-ahead: its gain drops
at once, returns in about 100 ms and keeps the output within 0.98.

**D-164 No ear is ever left out (decided for the T16 review; extends D-158).** Panning from one side to silence is right for no pair of ears: on headphones a sound at the
side hurts, and one that passes close by flips over in an instant. So a sound at the side reaches the other ear at about a sixth (-16 dB), and within
`MinDistance` its direction fades towards the middle: the position is the direction's x times 0.8 times the distance over `MinDistance` (at most 1),
on a curve of equal power. Front and back sound alike, as two loudspeakers cannot tell them apart.
