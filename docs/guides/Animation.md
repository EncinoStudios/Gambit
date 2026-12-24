# Animation

Skeletal and node animation from glTF, layered on a fixed tick, skinned on the GPU, inverse kinematics, morph targets,
and tweens of any reflected value. Decisions: D-116 to D-132, D-139, D-140, D-144, D-145.

## Importing

A `.glb`/`.gltf` with skins or animations becomes a `Model` with `Skeleton` and `AnimationClip` sub-assets. Adding the
model to a scene (`gambit prefab instantiate --prefab Assets/Hero.glb`, or `world:Instantiate("Assets/Hero.glb")` in a
script) gives:

- an entity with `Animator` (skeleton, the model's clips, one layer `Base` without a clip) for each skeleton;
- an entity with `MeshRenderer` and `SkinnedMesh` for each skinned mesh. Its vertices are in the space of the animator's
  entity: move that one, not the mesh;
- ordinary entities for nodes no skin uses (clips animate their `Transform`), and `BoneAttachment` entities for props
  that hang at a joint.

Vertices keep their four largest influences and a skeleton has at most 1024 joints; going over either is an import
warning. Joints are not entities. The animator is at the lowest node above all joints of a skin, and skins with the same
one share a skeleton: in a file with several characters, give each an armature node of its own. A file that refers to its
data over and over until it would not fit into memory, or whose nodes are nested more than 2048 deep, is an error (D-131).

### Markers

Clips carry events in the animation's `extras`, or in a file beside the model, `<model>.ganim`:

```json
{ "Clips": { "wave": { "Events": [ { "Time": 0.5, "Name": "WavePeak" } ] } } }
```

The sidecar is read by the importer; a tool that moves or packages the model must keep it next to it.

## Animator

`Layers` apply from the first to the last over the rest pose. Each has a clip, a time, a speed (negative plays
backwards), a weight, `Loop`, `Playing`, a blend mode (`Override`, or `Additive`: the difference from the clip's first
frame) and a bone mask (`Include` / `Exclude` / `Weights` of joint names, inherited down the hierarchy). A clip only
moves what it has curves for. Every field may be changed at any time, by code, the inspector or commands, and counts at
the next tick.

That holds for entities that clips move, too: while a clip turns a door, scripts may still move it. When no layer moves a
channel any more (the layer is stopped or faded out, its weight is 0), the joint goes back to its rest pose and the
entity to the value it had when the clip took it. A clip that does not loop holds its last frame, so an opened door stays
open until its layer is stopped (D-128).

```lua
Animation.Play(hero, "walk")
Animation.CrossFade(hero, "run", 0.2)
Animation.Play(hero, "wave", { Layer = "Arms", Loop = false })
Animation.SetLayerWeight(hero, "Arms", 0.5)

for _, event in ipairs(world:Events("AnimationEvent")) do
	if event.Name == "FootstepL" then ... end -- Entity, Layer, Clip, Name, Time, Weight
end
```

An event fires when the time passes over it, once per pass; `SetTime` jumps and fires nothing; a layer of weight 0 fires
nothing. In a crossfade both clips fire, with their shares as `Weight`. A clip started with a negative `Speed` starts at its end. A crossfade begun during a crossfade starts from the pose that is visible.

## Root motion

`RootMotion` says what happens to the movement of the root motion joint over the ground (its horizontal position and turn
about the vertical): `Ignore` keeps it in the pose, `Extract` takes it out and puts the tick's movement in
`Pose.RootMotionTranslation` / `RootMotionRotation` for gameplay, `ApplyToTransform` moves the animator's entity.
The root motion joint is the first joint of the skin; when the clips move the armature above it instead, name that one in
`Animator.RootMotionJoint`.

## Joints

A joint is its name or its number from 1. `Animation.GetJointLocal` (relative to the parent joint), `GetJointModel`
(relative to the animator's entity) and `GetJointWorld` read the last pose; `SetJointLocal` and `SetJointModel` override
it for one tick, so call them every tick to hold a joint. A new animator
gets its `Pose` component in its first `Animation` phase; until then the joint functions give the rest pose. Made before
the animation update of a tick they apply to the sampled pose; made after it (`LateUpdate`), they change the pose at once.
`Animation.OffsetJoint` does not replace what the clips do but adds to it: it moves and turns a joint in the space of the
animator's entity, on top of its pose, for one tick (D-146). `BoneAttachment` keeps an entity at a joint.

## Inverse kinematics

Three components on the animator's entity bend its pose towards targets, each holding a list, so a character can have two
legs and two arms (D-139, D-144):

| Component | Element | Does |
|---|---|---|
| `LookAt` | `Aims` | turns a joint, and any above it that have a share, so that `Forward` points at the target |
| `ChainIK` | `Chains` | bends the joints from `Root` to `Tip` (FABRIK), with cones and hinges |
| `TwoBoneIK` | `Limbs` | bends two bones (analytic): a pole for the knee or elbow, soft approach to straight |

```lua
-- A hand reaches for an entity, the head and the neck look at it.
Animation.SetTwoBoneIK(hero, "Hand.L", { Target = ball })
Animation.SetLookAt(hero, "Head", { Target = ball, Shares = { Neck = 0.5 } })
-- A tail or an arm with more bones, its first joint within 30 degrees of the rest direction.
Animation.SetChainIK(hero, "TailTip", { Root = "Tail1", Target = Vec3(0, 1, -2), Limits = { Tail1 = { Cone = 30 } } })
Animation.RemoveIK(hero, "Hand.L")
```

Calling a `Set` function again changes the element of that joint and keeps what the options do not name. The elements are
component data like any other: the inspector, commands, scene files and tweens (`"TwoBoneIK.Limbs.1.Weight"`) reach them.

- **Targets** are a place in the world, or an entity with an offset (and rotation) in its space. They are of the current
  tick: parents and the joints that props hang on are followed on demand, and a character whose target hangs on another
  one is solved after it (in a circle, the smallest UUID first).
- **Relative to the pose:** a limb with `FromPose` has no `Target` but holds on to where the clips have its joint, moved by
  `Offset` along the axes of the world and turned by `Rotation` on top of the joint's own (with `RotationWeight`). That
  place is taken before joints are offset, so lowering the hips with `OffsetJoint` leaves the feet where they were (D-146).
- **Order:** clips, then `SetJointLocal` / `SetJointModel`, then `OffsetJoint`, then `LookAt`, `ChainIK`, `TwoBoneIK`, each
  list from first to last. What should come after IK is set in `LateUpdate`.
- Solvers turn joints and never change lengths. `Weight` 0 leaves the pose as it is; `RotationWeight` turns the end of a
  limb (a foot, a hand) to the target's rotation. Out of reach, a limb points at the target.
- A look-at follows up to `MaxAngle` and stays there; a target further behind lets the head turn back to the pose, so that
  it does not swing from one shoulder to the other when something passes behind it (D-147).
- **Edit mode** shows IK too, so targets can be dragged into place in the editor.
- A missing joint, a chain that does not run downwards, a value that is not a number and a target entity that never
  existed are reported like other animation problems. A target entity that is destroyed or disabled later is not: its
  element waits.

**Limits of FABRIK.** It counts on bones of fixed length, so uneven scales on joints inside a chain make it only get near
the target (scales above the chain do no harm; two-bone IK stays exact either way). With tight limits it may stop short
of a target that another pose within them would reach, and jump from one pose to another while the target moves: give the
chain more `Iterations`, or split it.

**Foot placement.** `Projects/FeatureTest/Scripts/FootPlacement.lua` is the example, for characters that stand, walk or
climb stairs. After physics has moved the character it casts a ray under each foot. The height of the ground there, against
the plane the character stands on, is the `Offset` of the foot's limb with `FromPose`, the slope its `Rotation`, and the
lower of the two offsets moves the hips with `OffsetJoint`. So a foot that the clip lifts is lifted above a slope as
well, and on flat ground the pose is the clip's, bit for bit. Where the ground jumps, at a step, feet and hips follow at a limited speed;
heights are kept in the world for that, as the character jumps up the step, too.

## Morph targets

A glTF mesh with morph targets (blend shapes) imports them with their names (`extras.targetNames`, else `Target #0` and
so on) and default weights. Instantiating the model gives each entity with such a mesh a `MorphWeights` component, one
weight per target; without it, or beyond its length, the mesh's own weights apply (D-140, D-145). Weights beyond 0 to 1
and negative ones are fine. `gambit asset info` lists a mesh's targets.

```lua
Animation.SetMorphWeight(head, "Smile", 0.5)          -- by name or by number from 1
local weights = Animation.GetMorphWeights(head)       -- { Smile = 0.5, ... }
Animation.Tween(head, "MorphWeights.Weights.1", 1, 0.3)
```

Clips blend the weights they have curves for like joints: layers, crossfades and additive layers apply, and a layer that
stops gives the rest values back. A glTF clip has curves for all targets of a mesh, so two clips that each move a few of
them (a blink over speech) go on additive layers. Weights that no clip animates are gameplay's. Like other entity values, weights are not
previewed in edit mode. A weight that is not a finite number counts as the mesh's own.

A compute pass deforms the mesh before it is skinned, so shadows, depth and colour agree, and weights are interpolated
between ticks. It runs when an entity's weights change, once however many views draw it, and only for what a view or a
shadow map draws; a mesh with all weights at 0 costs nothing. Bounds grow by how far the targets reach, so nothing is
culled by mistake. Physics does not see morphs. Every vertex that a target moves takes 40 bytes on the GPU; a mesh whose
targets together need more than the device shows a shader at once (128 MB on the smallest, gigabytes on most) is drawn
without them, with a warning.

## Vertex caches and baked cloth

A vertex cache (`.gvcache`, D-141) holds where every vertex of one mesh is in every frame: cloth, a soft body, water in a
glass, anything a tool computed. The `VertexCache` component plays it on the mesh of the entity's `MeshRenderer`; `Time`,
`Speed`, `Loop` and `Playing` are its fields, so gameplay, tweens and saved scenes hold them, and copies of an entity play
at their own times.

```lua
Animation.PlayCache(flag, "Assets/Cloth/Flag.gvcache", { Speed = 1.5 })
Animation.StopCache(flag)
```

The same compute pass as for morph targets decodes the two frames around the drawn time, so only those are on the GPU,
and the draw is culled by the frames' bounds. A cache fits one mesh (the same number of source vertices); it does not fit
a model drawn whole, and a mesh with morph targets draws the cache instead of them. Such problems are reported like other
animation problems. Physics does not see a cache. The file format is in [FileFormats](FileFormats.md#vertex-caches-gvcache),
so a pipeline can write it.

### Baking cloth

`cloth.bake` simulates a mesh of the project and writes the cache:

```sh
gambit cloth.bake --mesh Assets/Cloth/Flag.gltf --path Assets/Cloth/Flag.gvcache \
  --frames 60 --wind '[9, 0, 0.8]' --gust 0.5 --seed 3 --drag 3 --bend-stiffness 0.6 \
  --pin-boxes '[{"min": [-0.01, -2, -1], "max": [0.01, 1, 1]}]'
```

- **Space.** Everything is in the space of the mesh, in metres and seconds, gravity included: bake for the orientation
  the entity will have. Scale is not applied.
- **Mesh.** Vertices at one position move as one (the splits of UV seams and hard edges stay together, hard edges stay
  hard). Edges keep their length, the other diagonal of each quad is held as firmly as the one that is there, and pairs
  of edges that go straight on resist bending. A grid with evenly sized quads cut in alternating directions behaves best.
  Skinned meshes and meshes with morph targets are refused.
- **Pins** stay where the mesh has them: `pinAbove` (a height), `pinBoxes`, `pinColor` (vertex colour).
- **Wind** is the velocity of the air; `gust` varies it (from `seed`), `drag` is how fast it takes the cloth along.
- **Colliders** are planes, spheres, capsules and boxes, at a `position` and `rotation`, or moving along `keys`. In a
  loop their keys cover one duration and end where they begin. Only vertices collide: keep them a `thickness` away, and
  use a finer mesh where a small collider slips between them.
- **Loops** (the default): `warmup` lets the cloth settle, the gusts repeat with the duration, and the first
  `blendFrames` (a quarter of the frames) fade from what followed the last frame; edges keep their length on the way.
- The cloth does not collide with itself.

The same arguments give the same file, byte for byte, on every platform. A host can show progress and cancel
(`EditorContext::SetProgressHandler`); a cancelled bake writes nothing. A bake simulates at most 2^31 vertex steps
(vertices times frames, those of the warmup and the loop included, times substeps), some twenty minutes.

A fine mesh stretches further than `maxStretch` with the default substeps (the command says by how much): 5041 vertices
reach 13 percent in a light wind and 36 in a strong one with 20, and 7 instead of 13 with 40. Keep cloth to about 5000
vertices: 20 000 crumple and stretch to twice their length, with 60 substeps too, because a step carries a correction
only so many edges far.

A tool's own simulation arrives the same way, as a `.gvcache` or as glTF shape keys with a clip
([docs/pipeline](../pipeline/README.md#simulated-cloth-and-other-moving-shapes)).

## Order in a tick

`PrePhysics`: tweens. `Animation`: time advances and events are collected, layers are sampled and blended, overrides
apply, then offsets of joints, then IK. `Transform`: bone attachments, then world transforms. Clips that move entities write `Transform` in `Animation`,
so physics bodies follow one tick later.

## Tweens

```lua
Animation.Tween(door, "Transform.Translation.y", 3, 1.5, "SineInOut")
Animation.Tween(hero, "Animator.Layers.2.Weight", 0, 0.3)
Animation.Tween(lamp, "PointLight.Color", Color(1, 0.4, 0.1), 2, { Mode = "PingPong" })
```

The path is `Component.Field`, further into structs, array elements (from 1) and one part of a vector. A new tween of the
same field replaces the old one. The last tick writes the target exactly and emits `TweenFinished` (`Entity`, `Field`);
`Loop` and `PingPong` go on until `Animation.StopTween`. Easings: `Linear`, and `In`, `Out`, `InOut` of `Quad`, `Cubic`,
`Sine`, `Expo`, `Back`, `Elastic` and `Bounce`. Tracks are data in the `Tween` component, so scenes can hold them.

## Drawing

Skinned meshes are skinned in the vertex shaders (colour, depth and shadow passes) with the pose interpolated between the
last two ticks, and are culled by the box their pose can fill. After teleporting an animated character call
`entity:ResetInterpolation()`.

## When something does not animate

A clip, joint, layer or morph target name that does not exist is a script error. An `Animator` that asks for a clip that cannot be
loaded, or a mask that names no joint, is reported: `sim.run` lists it as a warning and `gambit test` fails the test
(D-113).

## What it costs

A hundred characters of 50 joints with three layers each (override, masked override, additive) take about 1.6 ms per tick
on one core (Release), and as much when nobody sees them or their clips stand still: a pose is part of the simulation. A
layer of weight 0 costs next to nothing, a disabled entity nothing (D-132). Skinned draws add one matrix per joint to the
frame's joint buffer.

Two two-bone legs on each of those hundred characters add about 0.3 ms per tick, 0.4 ms when their targets and poles are
entities (Release, one core; measured with the 17-joint test rig and one layer). Deforming a mesh of 50 000 vertices that all move takes about 1.6 ms with one active
target and 2.8 ms with four, about 0.2 ms of it on the CPU. These are numbers of Mesa's software renderer on four cores,
where the compute pass runs on the CPU: a GPU is many times faster. A morphed entity keeps its own copy of the mesh's
positions and attributes (72 bytes per vertex) until it has not been drawn for 120 frames.

A vertex cache of 5041 vertices and 120 frames is 5.3 MB (10 bytes per vertex and frame before compression, which gains
little on moving cloth), loads in 5 ms and bakes in 7 s with the default 20 substeps (13 s with 40). Playing it costs one
frame decode (0.03 ms) per new cache frame, an upload of 60 KB and a dispatch: 0.1 to 0.2 ms of CPU per drawn frame and
0.3 to 0.6 ms until Mesa's software renderer is done (Release, four cores). The simulation only advances a time.

## C++

`AttachAnimation(world, setup)` adds the systems; `Animation/AnimationControl.h` and `Animation/Tween.h` are what the
Lua table uses. `World::Copy` copies the whole animation state.
