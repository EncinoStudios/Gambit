# Physics

Jolt 5.6, deterministic (D-011), one step per tick. Components are the truth (D-100): change them and the simulation
follows. Decisions: D-100 to D-115.

## Bodies and colliders

`Box`, `Sphere`, `Capsule`, `Cylinder`, `ConvexHull` (a mesh or inline points) and `Mesh` colliders give an entity its
shape; `RigidBody` makes it `Dynamic`, `Kinematic` or `Static`. Without a `RigidBody` colliders are static. Colliders of
child entities that have no body of their own join their parent's (compound). Mesh colliders are for static and kinematic
bodies. A model brings colliders for nodes named `..._COL`, `_BOXCOL` and the like (`FileFormats.md`). `Transform` scale is part of the shape (spheres: largest axis; capsules, cylinders: larger of X and Z, and Y).

- Dynamic: moved by gravity, contacts, joints and `Physics.AddForce` / `AddImpulse`. Writing its `Transform` teleports it.
- Kinematic: moved by its velocity, or by writing its `Transform` (it pushes what is in the way).
- `Mass` 0 means from the shape's volume at 1000 kg/m^3. `IsSensor` detects and pushes nothing. `MotionQuality`
  `LinearCast` stops fast bodies from tunnelling.

## Layers

`Physics.Layers` in the project file names up to 32 layers; `Physics.Collisions` limits who collides with whom (a layer
without a rule collides with all; either side can refuse). `Physics.MaxBodies`, `MaxBodyPairs` and
`MaxContactConstraints` are capacities: going over one is an error that names it.

## Events and queries

`world:Events("CollisionEnter")` (also `CollisionStay`, `CollisionExit`, `TriggerEnter`, `TriggerExit`, `JointBroken`):
`EntityA`, `EntityB`, `Point`, `Normal` (A to B), `Impulse`; the sensor is `EntityA`. Sleeping does not end a contact.
`Physics.Raycast`, `RaycastAll`, `ShapeCast` and `Overlap` take `{ Layers, IncludeSensors, Ignore }` and see the bodies
as the last physics step left them.

## Characters and joints

`CharacterController` is an upright capsule (`Height`, `Radius`, `MaxSlopeDeg`, `StepHeight`). Steer it with
`Physics.MoveCharacter(entity, velocity)`; read `IsGrounded`, `GroundEntity` and `Velocity`. Writing `Velocity.y` launches
it, also in the air. `GravityFactor` is its share of gravity: at 0 it follows all of the velocity (climbing, flying). Its
origin is the middle of the capsule: to crouch, change `Height` and move the `Transform` by half the difference. In the air
it has only the velocity it is given: add that of the platform it jumped off if it should keep it.

`FixedJoint`, `HingeJoint` (limits, motor) and `DistanceJoint` connect to `ConnectedEntity` or the world, and break above
`BreakForce` / `BreakTorque`. Jointed bodies pass through each other unless `CollideConnected` is set. An entity has one
joint of each kind; child entities without a body carry more for the same body (glue between many chunks).

## Small and thin things

The smallest half extent is 1 mm. A stack of thin bodies sinks into itself unless each is thicker than four times the number
of bodies in the stack times what gravity moves a body in one collision step (`g / rate^2`: 2.7 mm at 60 Hz with one step,
0.04 mm with 8). Raise `Physics.CollisionSteps`, and build tabletop scenes ten times as large, with ten times the
gravity (D-115).

## When something does not simulate

Content that physics cannot use (a collider of no size, a `RigidBody` without a collider, a joint whose other end does not
exist, a capacity that is too small) is an error in the log. `sim.run` lists it as warnings and `gambit test` fails the
test (D-113). A joint whose other end is destroyed or disabled during play just ends.

## What it costs

Only what moves or changes costs time: a level of 10 000 static colliders takes about 0.4 ms per tick (they are compared
with what they were), 1000 boxes that move about 3 ms on four cores and 0.4 ms once they sleep. Spawning or destroying an
entity with a collider reads the level anew (5 ms at 10 000 colliders), once per tick however many there are.

## C++ and debugging

`AttachPhysics(world, setup)` adds physics to a world; `PhysicsWorld::Find(world)` gives queries and the command queue;
`World::Copy` copies the whole physics state. `Physics.DrawColliders()` outlines every collider (grey static, green
awake, blue asleep, yellow kinematic, magenta sensor).

```lua
Physics.AddImpulse(ball, Vec3(0, 4, 0))
local hit = Physics.Raycast(eye, forward, 50, { Ignore = player })
if hit then Log.Info(hit.Entity.Name, hit.Distance) end
```
