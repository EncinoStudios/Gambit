# T13 review

Verdict: **APPROVE-WITH-FIXES**. The brief is covered without stubs, and what it is about, a simulation that repeats and can
be copied, held. But it read the whole level every tick, content that physics could not use went missing without a word to
`sim.run` or `gambit test`, and copies could go another way than their original after long play. All fixed, together with the
two decisions of the orchestrator (`CollideConnected`, forces without a limit).

Evidence: each fix has a regression test that was seen to fail without it, or a mutation of the fixed line that the tests
caught. New: `PhysicsStressTests`, `PhysicsHostileTests`, `PhysicsTruthTests`. Commits `T13 review: ...`; log in `T13-notes.md`.

## Fixed

| Area | Problem | Fix |
|---|---|---|
| Joints | Jointed bodies collided, so a door jammed in its frame. | `CollideConnected`, default false (D-108). |
| Joints | A body could be glued to one other only. | Joints of child entities belong to the body above them (D-112). |
| Joints | With `CollisionSteps` above 1 only the load of the last step counted: an impulse never broke a joint. | The highest load of all steps. |
| Forces | Capped at 1e6, too little for a 5 m cube. | No cap; the change of speed is limited (D-111). |
| Reports | A collider of no size, a joint without its other end or a full capacity was only a line in the log. | Warnings of `sim.run`, failure of `gambit test` (D-113). |
| Copies | Jolt's search trees depend on their history, and had a say in who wakes up and where a stuck character goes. | `ExactBroadPhase` judges by the bodies' own bounds, in a fixed order. |
| Bodies | A dynamic body that can only be kinematic was replaced every tick; a velocity given to a kinematic body in the tick of a `Transform` edit was lost; a tilted entity tilted its character. | Fixed in the body sync. |
| Bodies | A needle-like body got a negative moment of inertia from rounding and turned against a push. | Such a tensor is conditioned; exact ones stay as they are. |
| Characters | On ground too steep to stand on they crept down at a constant 0.65 m/s. | They slide like anything without friction. |
| Characters | No jump in the tick in which one crouched. | The ground is kept when the capsule changes. |
| Cost | 10 000 static colliders cost 13 ms per tick with nothing moving. | `BodySources` describes only what changed: 0.4 ms. |
| Tests | An assertion of Jolt that failed was only logged, and hostile tests hid the log. | The test executable fails. |
| Stubs | The language server reported correct scripts that use `Get`. | `type.weakNilCheck` in `.luarc.json`. |

## The eight points

1. **Copies.** 900 random games of 400 ticks (joints that break, sleepers woken, bodies made and destroyed, characters on
   platforms, sensors), each in a world, copies, copies of copies and a fresh copy of every tick: equal hashes at every tick.
   Hidden state could differ unnoticed until something touched it; that was the history of the search trees, and is gone.
   Contact events and their order are part of the hash. `World::Copy` refuses to run inside a tick.
2. **Truth of components.** Every field changed on a sleeping body gives what it gives when set at the start. Below two
   rotated and scaled parents a body is within 0.1 mm of a free one after 10 000 ticks: the simulation goes on from its own
   pose, so nothing adds up, and it never takes its own write for an edit. Handing a sleeping body to another parent can
   wake it by rounding; it stays where it is.
3. **Threads and lifetimes.** Address, leak and undefined-behaviour sanitizers: nothing in the engine or in Jolt.
   ThreadSanitizer: only the owner field of `JPH::Mutex`, read without the lock by its own debug assertion. Worlds on four
   threads at once and worlds destroyed in any order are tests now.
4. **Hostile content.** 14 values in every number of every component, from the start and while running, and 20 000 broken
   hulls and meshes: no crash, assertion or number that is not finite. A scene file with a number that is too large or no
   number is refused with file and field. A body that cannot be made fails a test, because a missing wall is lost content
   (D-113). Out-of-range numbers that still make sense are clamped without a word (D-105); negative sizes count as positive.
5. **Characters.** All cases of the list are tests. One thing could not be done in Lua: ignoring gravity, for climbing and
   flying. That is `GravityFactor` now (D-114). A character does not keep the speed of a platform that it leaves.
6. **Events and queries.** As decided, also for compounds, for bodies whose type or sensor flag changes while they touch, and
   for any number of threads.
7. **Cost** (Release, 4 cores). 1000 moving boxes: 3 ms, of which Jolt 60 %, write-back 25 %, events 10 %, reading 4 %;
   0.4 ms asleep. 10 000 still colliders: 0.4 ms.
8. **Later tasks.** T14: a kinematic body that follows a bone by its `Transform` pushes and carries. T20: `Sync` matches bodies
   to an edited scene without a step and without changing a component (tested), so picking and outlines work outside play
   mode. T23 attaches physics as the other hosts do. T28: real cards are too thin, and stacks need more collision steps;
   what to do was measured (D-115). T29: 216 chunks with 540 joints are made and broken within 10 ms.

## Considered and left as it is

- Each physics world has its own threads and 16 MB of scratch memory. Rollback that keeps many copies should share them.
- An unknown key in an options table (`{ Ignor = player }`) is an error when it runs, but the language server is silent.
- D-100 to D-110 are right as they stand; nothing speaks against one of them.

## Outside the task

- `mikktspace.c:1667` shifts a 32-bit number by 32 (undefined behaviour in vendored code, reached by tangent generation).

## Open decisions

- `DistanceJoint` has no spring. Dragging a chip or a crate with the mouse (T28) wants one; a kinematic body that carries
  works without. Add `Frequency` and `Damping` with T28, or now?
