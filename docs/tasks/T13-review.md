# T13 review

## For the reviewer (orchestrator)
Decided after trying the implementation from Lua; implement both with regression tests:
1. **`CollideConnected`** on all joints, default false (D-108, changed). Reproduced: a door (`BoxCollider` 1 x 1.8 x 0.1 m)
   hinged at the face of its static frame swings 5 cm and jams. The pair must collide again when the joint breaks, is removed
   or is switched off, also in a copied world, and the filter must not depend on thread timing. Two bodies can share several
   joints.
2. **Forces and impulses have no cap of 1e6.** A 5 m cube weighs 125 t at the default density and needs more. Require finite
   values; what protects Jolt is the clamp on the resulting speed.

Points to settle with evidence:
1. **Copies**: continue copied worlds under stress (joints that break after the copy, sleepers woken after it, bodies created
   and destroyed on both sides, characters on moving platforms, touching sensors, a copy of a copy, a copy taken between two
   phases or inside a system) and compare every tick. Is the hash enough, or can hidden state differ for long unnoticed?
2. **Truth of components (D-100)**: edits of each field at runtime, by Lua, by commands, by re-parenting, by scaling a parent,
   on sleeping bodies; edits in the same tick as forces; an entity disabled and enabled again. Does write-back into a parented,
   rotated and scaled hierarchy drift over 10 000 ticks, and does rounding ever make the engine see its own write as an edit?
3. **Threads and lifetimes**: run the physics tests with ThreadSanitizer and AddressSanitizer (Clang, scratch build directory,
   delete it afterwards). Many worlds at once, worlds destroyed in any order, no global state left behind.
4. **Hostile content**: every collider, joint and character field with NaN (from files, too), infinities, zero, negative and
   huge values, degenerate hulls and meshes. No assert, crash or NaN in a component. Does the author **see** the report in
   `sim.run` and in `gambit test`, or does it disappear in a log? A body the author asked for that does not exist is close to
   data loss (D-097): decide and say why.
5. **Characters**: steps, slopes, ceilings, moving and rotating platforms, pushing and being pushed, two characters, low walls,
   sticking to downward stairs, jumping off a platform. T27 (parkour) will build on it: is anything missing that Lua
   cannot add?
6. **Events and queries** against D-102, D-103, D-106 and D-107, for compound bodies, sensors, statics turned dynamic, and
   the order across thread counts.
7. **Cost**: profile the 1000 boxes scene. How much is Jolt, how much is ours (gathering, comparing, write-back)? A world with
   10 000 static colliders and nothing moving should cost close to nothing per tick.
8. **Later tasks**: T14 (attached bodies, bone colliders), T20 (collider gizmos and play mode), T23, T28 (cards 0.3 mm
   thick: is that size possible?), T29 (hundreds of glued chunks created in one tick).
