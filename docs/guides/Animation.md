# Animation

Skeletal and node animation from glTF, layered on a fixed tick, skinned on the GPU, and tweens of any reflected value.
Decisions: D-116 to D-132.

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
gets its `Pose` component in its first `Animation` phase; until then the joint functions give the rest pose. Made before the animation update of a tick they apply to the
sampled pose; made after it (`LateUpdate`), they change the pose at once. `BoneAttachment` keeps an entity at a joint.

## Order in a tick

`PrePhysics`: tweens. `Animation`: time advances and events are collected, layers are sampled and blended, overrides
apply. `Transform`: bone attachments, then world transforms. Clips that move entities write `Transform` in `Animation`,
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

A clip, joint or layer name that does not exist is a script error. An `Animator` that asks for a clip that cannot be
loaded, or a mask that names no joint, is reported: `sim.run` lists it as a warning and `gambit test` fails the test
(D-113).

## What it costs

A hundred characters of 50 joints with three layers each (override, masked override, additive) take about 1.6 ms per tick
on one core (Release), and as much when nobody sees them or their clips stand still: a pose is part of the simulation. A
layer of weight 0 costs next to nothing, a disabled entity nothing (D-132). Skinned draws add one matrix per joint to the
frame's joint buffer.

## C++

`AttachAnimation(world, setup)` adds the systems; `Animation/AnimationControl.h` and `Animation/Tween.h` are what the
Lua table uses. `World::Copy` copies the whole animation state.
