# T13 notes (running log)

## State
Done and reviewed (`T13-review.md`); status `done`.

## Facts
- Jolt 5.6.0 as the own target `gb_jolt` (ThirdParty/CMakeLists.txt): 52 s with GCC Debug on 4 jobs, about 70 s
  of a full Release build. No patch of the vendored sources was needed.
- Scale test (1000 boxes, 180 ticks, GCC Release): about 3.6 ms per tick; Debug about 39 ms (before the review).
- `ContactCollector` runs on job threads; records are sorted by content before use.
- Jolt fills a removed constraint's slot with the last one; `Impl::Joints` mirrors that order for copies.
- Jolt asserts on a new body faster than its velocity limits: `MakeBody` clamps (a test covers extreme values).
- The copy test was checked to fail when Jolt's state or contact cache is not restored.
- MSVC's checked iterators found a test bug GCC and Clang did not (iterators of two temporaries).

## Open
- World hashes are compared between runs and thread counts on one machine, not between platforms.
- GambitRuntime does not run simulations yet; a host calls `AttachPhysics` (EditorContext does).

# Review (running log)
Done:
1. `CollideConnected` (a `GroupFilter` over the jointed pairs, `Internal/JointedPairs.h`), joints of child entities (D-112),
   forces without a limit (D-111). Bugs fixed with regression tests: a dynamic body forced to be kinematic (mesh collider, all
   axes locked) was replaced every tick; a velocity given to a kinematic body in the tick of a `Transform` edit was lost; a
   copy made before the first tick treated edits differently; a tilted entity tilted its character's capsule.

2. Problems of physics reach `sim.run` (warnings) and `gambit test` (failure), D-113; both report lists are bounded.

3. Cost and copies. `BodySources` remembers what it read and only describes what changed; 10 000 statics (Release): first
   attach 246 -> 20 ms, 10 000 rays before the first step 1143 -> 9 ms, a still tick 13.4 -> 0.4 ms; 1000 boxes 4.0 -> 3.0 ms
   moving, 3 -> 0.4 ms asleep. New stress test (`PhysicsStressTests.cpp`): random gameplay in a world, in copies, copies of
   copies and a fresh copy of every tick. It found that Jolt's trees had a say in who wakes and in where a character that
   is stuck in several bodies goes: `ExactBroadPhase`. 900 seeds of 400 ticks agree (the test runs three of them).

4. Every number of every physics component set to 14 hostile values (`PhysicsHostileTests.cpp`, driven by reflection), every
   field changed on sleeping bodies, drift, characters (`PhysicsTruthTests.cpp`, `PhysicsCharacterTests.cpp`). The test
   executable fails when an assertion of Jolt failed; before, only the log said so. Bugs fixed with regression tests:
   a needle-like body turned against a push (negative inertia), a character crept down steep ground at a constant 0.65 m/s,
   one that crouched could not jump in that tick, a joint did not break by a blow in any but the last collision step.
   `GravityFactor` of characters (D-114), small and thin things (D-115). ThreadSanitizer: 83 physics test cases, nothing
   but the owner field of `JPH::Mutex` (read without the lock by its own assertion). LuaLS 3.15.0 over the stubs and the
   FeatureTest scripts: only deliberate misuse, now annotated.

5. AddressSanitizer with leak and undefined-behaviour checks over 84 physics test cases: only a shift in the vendored
   mikktspace. Broken hulls and meshes (400 in the test, 20 000 once), bodies on a moved parent (T14). Of the 3.1 ms of
   1000 moving boxes Jolt takes 1.8, write-back 0.8, events 0.3, reading 0.1. Findings in `T13-review.md`.
