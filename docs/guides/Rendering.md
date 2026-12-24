# Rendering guide: device, shaders, golden tests

Gambit renders through **NVRHI on Vulkan** (D-030). Engine code talks to the GPU with NVRHI handles
(`nvrhi::TextureHandle`, command lists, pipelines); Vulkan itself stays inside `Gambit/RHI/Vulkan/`.

## Device model (`RHI/GraphicsDevice.h`)

- `GraphicsDevice::Create(spec, window)` makes a windowed device (GLFW surface + swap chain) or, with
  `spec.Headless`, one with offscreen back buffers; the frame API is identical. `Application` owns one when
  `ApplicationSpecification::EnableGraphics` is set (the runtime does; `--no-gpu` turns it off) and calls layers'
  `OnRender` between `BeginFrame()` and `Present()`.
- Per frame: `if (device.BeginFrame()) { draw into device.GetCurrentFramebuffer(); device.Present(); }`. `BeginFrame`
  waits for the frame slot (`FramesInFlight`, default 2), recreates the swap chain on resize / VSync change / out of
  date, and returns false when nothing can be drawn (zero-sized window). Never keep back-buffer handles across frames.
- Requirements: Vulkan **1.3** (loader and device) with timeline semaphores, synchronization2 and dynamic rendering
  (NVRHI uses the core 1.3 entry points); one queue family for graphics + compute (+ present). GPU choice: preferred
  index/name, else discrete > integrated > virtual > CPU. Optional features (`GetInfo().Features`) are enabled when
  present — check before use. Lavapipe (Mesa) is the reference software device.
- Validation (`spec.EnableValidation`, default in Debug) = Khronos layer + NVRHI validation; messages go to the core log
  and errors are counted (`GetValidationErrorCount()`, must stay 0 in tests).
- Conventions: NVRHI flips the Vulkan viewport, so clip space is **+Y up** with depth 0..1 (GLM's zero-to-one
  matrices work unchanged), the framebuffer origin and UV (0, 0) are top-left, and front faces are **clockwise** on
  screen (NVRHI default); scene meshes are counter-clockwise (glTF, D-044), so their pipelines set
  `frontCounterClockwise`. Textures read back with `ReadbackTexture` / `ReadbackBuffer` need `keepInitialState`.
- Back buffers: windowed 8-bit sRGB (or UNORM) BGRA/RGBA; headless exactly `spec.BackBufferFormat`
  (default `SRGBA8_UNORM`). Write linear values to sRGB targets; encode with `ColorSpace.glsl` for UNORM ones.

## Shader workflow (D-031)

1. Add `Gambit/Shaders/<Name>.<vert|frag|comp|geom>.glsl` (`#version 460`). Shared code goes in
   `Gambit/Shaders/Include/` and is included with `#extension GL_GOOGLE_include_directive : require` +
   `#include "File.glsl"`.
2. Bindings: `layout(set = S, binding = B)`, every `B` unique within a set across resource types; build layouts with
   `MakeBindingLayoutDesc(visibility, S, { ... })` (zero NVRHI binding offsets). Push constants:
   `layout(push_constant)` + `BindingLayoutItem::PushConstants`.
3. Build: CMake compiles every shader with the glslang built from `ThirdParty/` (`--target-env vulkan1.2`, `-g` in
   Debug, depfiles track includes); a compile error fails the build with glslang's message. The SPIR-V is embedded into
   the binary (`gb_add_shaders`), no loose files ship.
4. Use: `device.GetShaderCache().Get("<Name>.<stage>")` (stage from the suffix), or the helpers in
   `RHI/PipelineUtils.h`: `CreateComputePipeline`, `CreateFullscreenPipeline` + `DrawFullscreenTriangle` (the shared
   `FullscreenTriangle.vert` outputs `vec2 UV` at location 0). Test-only shaders live in `GambitTests/Shaders/`.

## Golden-image tests

- GPU tests are in doctest suite `gpu` and start with `GB_GPU_TEST(device)` (`GambitTests/src/TestUtils/GpuTest.h`):
  the shared headless device (validation on, 256×256), skipped with a message under `GB_TEST_NO_GPU=1` or without a
  usable Vulkan device, and a check that the test caused no validation errors.
- `Tests::CheckGoldenTexture(device, texture, "Name")` reads back and compares with `GambitTests/Golden/Name.png`
  (per-channel tolerance 2/255, ≤ 0.1 % bad pixels by default; float images are sRGB-encoded first). On mismatch the
  actual and diff images land in `build/test-output/`. `GB_UPDATE_GOLDEN=1` rewrites the golden and fails once:
  review the PNG, rerun without it, and say so in the commit message.
- Render goldens into a texture you create (fixed size, `keepInitialState`), not the shared back buffer; keep them small
  (≤ 256 px) and lavapipe-friendly. Numeric checks (readback + `CHECK`) beat goldens where values are known.

## Scene rendering (T08)

Data flows one way (D-032, D-044): components → `RenderExtractionSystem` (PreRender phase, also in edit ticks) →
`RenderScene` → `SceneRenderer::Render(scene, view, alpha, target)`. The renderer never reads the World.

- **Components** (`Renderer/Components/RenderComponents.h`, reflected): `MeshRenderer` (a Mesh or a whole Model,
  `SubmeshIndex` -1 = all, `MaterialOverrides` per slot, `CastShadows`, `ReceiveShadows`, `Visible`; `SubmeshIndex` and
  `MaterialOverrides` apply to Mesh assets only, a Model ignores them with a warning), `Camera`
  (perspective/orthographic, `VerticalFOV` degrees, `Near`, `Far`, `OrthoSize` = view height, `Primary`, `ClearColor`),
  `DirectionalLight` (`Illuminance` lux), `PointLight` and `SpotLight` (`Intensity` lumens, `Range` 0 = unlimited, cone
  angles in degrees). Cameras look and lights shine along the entity's **-Z**; +Y is up.
- **Extraction** copies active entities with a `WorldTransform` (add the `TransformSystem`) into lists sorted by UUID,
  each with its previous- and current-tick world matrix (`RenderTransform::Interpolate(alpha)`: lerp, shortest-arc
  slerp), and the world's simulated time of both ticks (`RenderScene::GetTime(alpha)`, the shaders' `u_Frame.Time`;
  it stands still in edit ticks). `Snap(entity)` drops one entity's previous transform (a teleport or respawn shows no
  motion) and `ResetHistory()` all of them and the previous time (after loading a scene). Its `DebugDrawList`
  (`GetDebugDraw()`) collects debug lines with durations in seconds of ticks; it is presentation state, never
  simulation state. It resolves the scene's environment (below).
- **A view** (`RenderView`): an id (`ViewId`), view and projection matrices (`MakeProjection`: reversed depth), clear
  color, `ExposureEV100`, debug options (`DrawDebugLines`, `Shapes`: bounds, lights, cameras).
  `RenderView::FromCamera(camera, alpha, aspect)` builds one from a scene camera (its id is the camera entity's UUID);
  the editor builds its own and gives each viewport an id of its own.

```cpp
SceneRenderer renderer(device, assets);                               // once; owns RenderResources and the passes
const RenderScene& scene = extraction.GetRenderScene();
if (const RenderCamera* camera = scene.FindPrimaryCamera(); camera != nullptr && device.BeginFrame())
{
    const glm::uvec2 size = device.GetBackBufferSize();
    RenderView view = RenderView::FromCamera(*camera, alpha, float(size.x) / float(size.y));
    Result<SceneRenderStats> stats = renderer.Render(scene, view, alpha, device.GetCurrentFramebuffer());
    device.Present();
}
```

**Passes** (each records into the renderer's command list with explicit inputs and outputs, `Renderer/Passes/`):
`MorphPass` (compute: deformed copies of the vertex streams of morphed meshes, D-140, and of meshes that play a vertex cache, D-141) → `ShadowPass` (casters →
cascade and local shadow maps) → `DepthPrepass` (opaque and masked draws → D32 depth, cleared
to 0, and `RG16F` view normals) → `AmbientOcclusionPass` → `ForwardPass` (opaque/masked against the prepass's
depth with `GreaterOrEqual` → `RGBA16F` scene color, pre-exposed, coverage in alpha) → `SkyboxPass` (the environment where the depth is
still empty) → `ForwardPass` again (blended draws back to front) → the post chain (below) → `DebugLinePass` (depth-tested lines, then
overlay lines, into the target with the view's depth). Each view id has view targets of its own (HDR scene color and
depth, `FindViewTargets(viewId)`), sized like its target and replaced when that size changes; the targets of views not
rendered for `TargetIdleRenders` renders are released, so an editor viewport and a game view can render in one frame.
Targets are any single-sampled framebuffer with one color attachment and no depth attachment (back buffers included;
nothing is kept across calls).

**Morph targets** (`Passes/MorphPass.h`, `Morph.comp`): `GpuMesh` holds the sparse deltas of all targets in one buffer.
Each drawn instance (entity, mesh, model node) with a weight that is not 0 has position and attribute streams of its own;
they are a copy of the mesh's plus one dispatch per active target, and normals and tangents are made unit length
afterwards. Draw commands name their streams, so no later pass knows about morphing.

**Vertex caches** (same pass, `VertexCache.comp`): a drawn `VertexCache` component has streams of its own as well. The
two frames around the drawn time are on the GPU (12 bytes per vertex each, in the order of the mesh's vertices); playing
on decodes and uploads one new frame per cache frame on the CPU, and the shader decodes, interpolates and turns the
tangents with the normals. Between two ticks the time is interpolated, the short way round a loop. The draw's bounds are
those of the two frames (for a skinned mesh the joints' bounds grow by how far the frames are from the bound shape), so
a cache that carries the mesh away is still drawn. A cache that does not fit the mesh is not played (reported once).

**Draw lists**: models draw every node's mesh at `world * node.ModelTransform` with the meshes' own materials;
materials are resolved (override, mesh slot, default material) for every submesh, then submeshes are culled against the
view frustum (`Frustum`, `AABB::Transformed`), opaque/masked
draws sorted by pipeline, material and mesh handle, blended ones by view depth. Lights: directional first, then spot and
point lights whose range sphere touches the frustum, at most `MaxLights` (256), in a structured buffer.

**GPU data** (`Renderer/GpuTypes.h` mirrors `Shaders/Include/SceneData.glsl`): set 0 = frame constants (binding 0),
lights (1), draw push constants (2: model matrix, normal matrix columns with the determinant's sign in `[0].w`); set 1 =
material constants (0) and five texture/sampler pairs (1..10: base color, metallic-roughness, normal, occlusion,
emissive; `MaterialData.glsl`); set 2 (forward pass and debug view) = shadow constants (0), shadow slices (1), cascade
maps (2), local shadow maps (3), a nearest sampler (4) and the view's ambient occlusion (5). Vertex streams: positions alone (stream 0), then normal, tangent, UV0, UV1, color interleaved (stream 1).

**Shading** (`PBR.frag`, `Include/PBR.glsl`): glTF metallic-roughness, GGX + height-correlated Smith + Schlick +
Lambert (Filament's formulation, roughness clamped to 0.045); normal maps in MikkTSpace (D-037) with `NormalScale` (the
vertex shader normalizes the transformed normal and tangent, so scaled draws shade like unscaled ones);
`BalanceEnergy` (from the BRDF table) scales the specular lobe up by what bounces between microfacets and the diffuse
part down by what the surface reflects (D-065); results above 65504 are clamped, NaN is black;
occlusion dims the environment's light only; emissive color × strength is a luminance (cd/m², pre-exposed like everything
else). Alpha: `Opaque` ignores alpha, `Mask` discards below `AlphaCutoff` in both passes, `Blend` blends over
what is behind (`SrcAlpha`, `1 - SrcAlpha`) without depth writes. Double-sided materials
draw back faces with the whole tangent frame flipped. Point and spot lights fall off with the inverse square, windowed to
zero at `Range`; spot cones fade between the inner and outer angle.

## Shadows and ambient occlusion (D-058, D-059, D-069, D-092, D-093, D-154)

- **Settings.** The project's `Rendering.Shadows` / `Rendering.AmbientOcclusion`, or a `RenderSettings` component that
  replaces both, sets the anti-aliasing and picks a debug view. `ShadowSettings`: `Enabled`, `CascadeCount` (1..4), `SplitLambda` (0 even,
  1 logarithmic), `Distance` (from the camera's near plane), `DistanceFade`, `CascadeBlend` (shares of the range),
  `Resolution` (1024..4096), `DepthFormat` (`D16`, `D32`), `ConstantBias`, `SlopeBias`, `NormalBias` (texels),
  `FilterSamples`, `BlockerSamples` (1..64), `LocalResolution` (256..1024), `MaxLocalLights` (0..8).
  `AmbientOcclusionSettings`: `Enabled`, `HalfResolution`, `Radius` (world), `Intensity` (exponent; 0 = off),
  `Falloff` (share of the radius over which samples fade), `Slices` (1..8), `Steps` (1..16 per side), `BlurRadius`
  (0..8), `BlurTolerance` (relative depth difference).
- **Lights.** `CastShadows`, `ShadowFilter` (`PCF`: `ShadowSoftness` is the filter's radius; `PCSS`: the penumbra
  follows `LightAngularDiameter` of the sun or `SourceRadius` of a lamp). `MeshRenderer.CastShadows` /
  `ReceiveShadows` per draw; blended materials cast nothing. `MaxLocalLights` goes to the point and spot lights that are
  brightest at the camera and well within the view; the shadows of those at the budget's edge fade, so that none pops.
- **Tuning.** Acne: raise `SlopeBias` or `NormalBias`. Shadows detached from their casters: lower them. Blocky or
  noisy soft shadows: more samples, or a shorter `Distance` (finer texels). Softness is capped at 1/32 of a cascade's
  side (1/16 of a local map's), so very soft shadows get narrower in the near cascades. PCF has one width everywhere, so
  it also darkens a lit crease (a wall that faces the sun and the ground before it) by up to half within
  `ShadowSoftness` of the corner; PCSS does not. In the hollows of smooth meshes (normals shared between triangles) the
  filter follows the surface instead (D-154), so what stands closer than `ShadowSoftness` above a strongly curved one
  shades it less there.
- **Limits.** One sun casts; occlusion is screen-space (what is off screen or hidden behind something does not
  occlude). World positions are floats: more than about 10 km from the origin they are coarser than the texels of the
  nearest cascade, and shadow edges crawl again when the camera moves. A spot light has one map, whose texels grow with
  the tangent of its cone: above about 70 degrees a point light's shadows are finer. Surfaces that are seen at a grazing
  angle take few occlusion `Steps` across their occluders and come out lighter; more steps help.
- **Memory.** Cascades: `CascadeCount` × `Resolution`² × 4 bytes (`D16`: 2), 67 MB by default, 268 MB at most. Local
  lights: one map per spot and six per point light of `LocalResolution`² × 4 bytes: 6 MB per point light by default,
  201 MB at most. Occlusion: three targets of 4 bytes per pixel and view (at half resolution 7 bytes in all).
- **Cost** (lavapipe, software, 1280×720): the sphere grid takes 23 ms per frame without shadows and occlusion, 64 ms
  with occlusion alone (40 ms at half resolution), 122 ms with shadows alone; the slow test "every shadow and
  occlusion" (PCSS sun, four cascades, two point and two spot lights, sky, bloom) about 0.4 s per frame. Where surfaces
  fill the picture, occlusion takes 90 ms (30 ms at half resolution), the sun's shadows 35 to 55 ms and those of each
  lamp 40 ms, nearly all of it texture lookups: `FilterSamples` per light, `Slices` × 2 × `Steps` for occlusion.

## Post-processing (D-049)

`AutoExposurePass` (only in `Auto` mode) → `BackgroundPass` (without a skybox) → `BloomPass` (only with bloom) → `TonemapPass`: exposure, bloom mixed in,
white balance, saturation, contrast (around 0.18), tone curve, sRGB encoding for UNORM targets → `SmaaPass` (unless
anti-aliasing is off).

- **`PostProcess` component.** On a camera's entity it applies to that camera; on an entity without a camera to every
  camera without its own (smallest UUID wins). Fields: `ExposureMode` (`Project`: the project's
  `Rendering.ExposureEV100`; `Manual`: `ExposureEV100`; `Auto`), `ExposureCompensation` (stops brighter),
  `AutoMinEV100`/`AutoMaxEV100`/`AdaptationSpeed`, `BloomIntensity` (0 = off), `OverrideTonemapper` + `Tonemapper`
  (`ACES`, `AgX`, `KhronosPBRNeutral`, `Reinhard`, `None`), `Contrast`, `Saturation`, `Temperature`, `Tint`. Without the
  component: project exposure and tonemapper, no bloom, no grading.
  Every value is bounded to the range of its field, and what is not a number counts as the default.
- **Auto exposure** is presentation only and runs on the GPU: a log-luminance histogram, the mean of its 10th to 90th
  percentile (black left out) shown as middle grey, approached by `1 - e^(-speed * dt)` per frame. It starts afresh on
  the view's first frame, on `RenderView::ResetHistory`, when the scene's history is reset (`World:LoadScene`) and when
  the camera is teleported (`Entity:ResetInterpolation`; `RenderView::HistoryEpoch` changes).
  `RenderView::DeltaTime` overrides the measured frame time. In this mode the scene is pre-exposed at EV100 10 (within
  the allowed range).
- **`ClearColor` is a display color** (D-068): it looks the same at every exposure, fixed or automatic (tone curve and
  grading still apply). The forward pass leaves the scene color's alpha as the coverage of the surfaces; after auto
  exposure, which only meters pixels the surfaces cover fully, `BackgroundPass` puts the color divided by the exposure
  in effect behind them. A visible skybox is light: it covers everything and is metered.
- `SceneRenderer::ReadExposureEV100(viewId)` reads the exposure back (tools and tests; it waits for the GPU).

## Anti-aliasing (D-121, D-134)

SMAA 1x (`Passes/SmaaPass`) with the reference's shader and lookup textures (`ThirdParty/smaa`, preset High): it needs
no history, so a frame depends on nothing but its scene.

- **Setting.** The project's `Rendering.AntiAliasing` (`SMAA`, the default, or `None`) is that of every scene; a
  `RenderSettings` component replaces it with its own `AntiAliasing` (with the rest of the component, also when the
  scene file does not name the field); `RenderView::AntiAliasing` overrides both. Pixel-exact views, and tests that are
  about something else, ask for `None`.
- **Passes.** Tonemapping writes into a texture of the view instead of the target; edge detection (luma, on the
  encoded values), blending weights and neighborhood blending (in linear light) follow, then the debug lines, which stay
  as they are drawn (as UI and text will). In 8-bit and float targets a pixel that no edge touches is copied bit for
  bit, and alpha stays everywhere.
- **Targets.** 8-bit targets get an 8-bit intermediate with an sRGB and a UNORM view; float targets one of their own
  format, never squeezed through 8 bits. Two more textures per view hold edges (2 bytes per pixel) and weights
  (4 bytes). With `None` none of them exist.
- **Debug view** `Edges`: the edges found, red at the left of a pixel and green at its top. Other debug views are not
  anti-aliased.
- **Cost** (lavapipe, software, 4 cores, 1280×720, a few meshes before a sky): about 20 ms per frame on top of 96 ms.
  A GPU is far faster; no hardware figure was measured.
- **Quality.** Against the same picture with 8×8 samples per pixel, averaged in linear light, this part of the error (root
  mean square) without anti-aliasing is left: 56 % at bars one pixel wide, 52 % at bars of 2.5 pixels, 48 % at quads turned
  by many angles (single ones 28 to 58 %), 67 % at textured cubes, 82 % at spheres. Curves gain least, single spheres
  between 22 and 109 %: how far a curve reaches into a row of pixels cannot be told from the picture.
  `SmaaTruthTests.cpp` holds the filter to this. Corners get slightly round, also those of unturned rectangles.
- **Textures.** The filter sees the picture, not the geometry, so it also smooths hard edges inside textures, which texture
  filtering has smoothed already: a turned checkerboard with cells of 5 pixels ends up about twice as far from the truth as
  without. Text and pixel art in the scene get softer: strokes one pixel wide lose 17 % of their contrast in linear light
  and a third of the pixels in and around the text change; it is 4 % at two pixels and 2 % at four. Small text belongs into
  the UI, which will be drawn after anti-aliasing; a pixel-art game uses `None`.
- **Limits.** No subpixel detail is recovered: lines thinner than a pixel still break up and crawl in motion, and
  shimmering inside textures and highlights is not touched. Edges are found by luma: two colors of about the same
  brightness (within 0.1 of the encoded range) keep a jagged edge.

## Environment lighting (D-048)

- **Which environment.** The `Environment` component of the active entity with the smallest UUID: `Environment` (an
  `.hdr` asset; null = the project's `Rendering.Environment`, else the built-in procedural sky), `Intensity` (cd/m² of
  a value of 1, default 10000), `Rotation` (yaw in degrees, counter-clockwise seen from above), `SkyboxVisible`,
  `SkyboxBlur` (0..1). Without a component the project's default applies, and without that nothing lights the scene
  from all around (new scenes have the component, D-067). An asset that is missing or broken is reported once and
  replaced by the built-in sky.
- **Orientation.** The middle of an equirectangular image is seen looking along -Z, its right half towards +X, its top
  row straight up (`EquirectFromDirection`).
- **Files.** Radiance `.hdr`, twice as wide as high (other shapes load with a warning and look stretched). Truncated
  and damaged files are refused.
- **Loading** projects the diffuse irradiance onto 9 spherical harmonics (CPU) and fades them where a small bright sun
  makes them ring (`RemoveRinging`, D-066). The first use bakes on the GPU
  (`EnvironmentBaker`, compute): the cubemap and its mips, then up to 6 levels prefiltered with GGX for roughness
  0, 0.2, ... 1. One BRDF table (256², `RG16F`) serves every environment and every
  renderer of a device (`GraphicsDevice::ShareTexture`).
- **Shading** (`Include/Environment.glsl`): split sum, with the energy that bounces between microfacets given back
  as for all lights (`BalanceEnergy`, D-065: a white surface in a white sky returns it all); material occlusion dims the diffuse part, and a specular occlusion
  term derived from it the reflection. Screen-space occlusion (D-069) multiplies into the same `ambientOcclusion`.
- **Adding HDRIs**: `python3 scripts/fetch_hdri.py <polyhaven_name> [--res 1k|2k|4k]`; two come with the repository in
  `Projects/Shared/Environments/` (`ATTRIBUTION.md`).

### Assets the renderer draws

| Asset | Source | Notes |
|---|---|---|
| `EnvironmentMap` | `.hdr` equirectangular images, built-in `Environments/Sky` | import setting `CubeSize` (power of two, default 512) |
| `Texture2D` | `.png` `.jpg` `.tga` `.bmp` (stb_image, through the VFS), glTF images | RGBA8 (sRGB or linear per `TextureImportSettings`), mips generated on the GPU (`GenerateMips.frag`, box filter in linear space, odd sizes weighted); HDR data decodes to RGBA32F (`.hdr` files are `Environment` assets, T09) |
| `MeshSource` | glTF meshes, `MeshFactory` | CPU `MeshData` (streams, 32-bit indices, submeshes with material slots, bounds); uploaded as `GpuMesh` |
| `Material` | `.gmat`, glTF materials | reflected struct `Material` (see FileFormats.md); `SetData` bumps the version and the GPU copy follows |
| `Model` | `.gltf` / `.glb` (cgltf) | node hierarchy + sub-assets (D-038); `ModelUtils::Instantiate` creates entities |

`RenderResources` creates GPU copies on first use and checks them once per frame: a reloaded asset or a new material
version is re-uploaded; assets that fail to load or upload are reported once and replaced (default textures, the
default material, no mesh), and a failed upload is retried only for another object or version of the asset. Each copy
holds its asset, so `AssetManager::UnloadUnused` keeps what is drawn; copies no draw asked for during
`IdleFramesBeforeRelease` frames (renders) are released. The renderer asks for the materials of culled submeshes too, so
what a scene uses stays on the GPU while it is out of view. Built-in assets have fixed handles (D-039):
`MeshFactory::GetHandle(PrimitiveMesh::Cube)`, `GetDefaultTextureHandle(DefaultTexture::Checker)`,
`Material::DefaultHandle`.

Golden tests of the renderer (`GambitTests/src/Renderer/SceneRendererTests.cpp`): a metallic × roughness sphere grid,
a textured glTF model rendered through a World, alpha mask/blend ordering, debug lines; numeric tests check the BRDF
luminance of a lit plane (directional, point and spot lights, the metallic-roughness texture), emissive output, normal
maps at any draw scale, mip filtering, float targets and mirrored winding. `ShadowRenderTests.cpp` checks shadow
positions, bias (no acne, attached contact) and penumbra profiles against a disk light; `OcclusionRenderTests.cpp`
the occlusion beside a wall against the sky the wall hides. Test models come from
`tools/gen_test_gltf.py` (output committed under `GambitTests/Assets/Models/`).
