# T13 notes (running log)

## State
All six checkpoints done and tested; status `review`.

## Facts
- Jolt 5.6.0 as the own target `gb_jolt` (ThirdParty/CMakeLists.txt): 52 s with GCC Debug on 4 jobs, about 70 s
  of a full Release build. No patch of the vendored sources was needed.
- Scale test (1000 boxes, 180 ticks, GCC Release): about 3.6 ms per tick; Debug about 39 ms.
- `ContactCollector` runs on job threads; records are sorted by content before use.
- Jolt fills a removed constraint's slot with the last one; `Impl::Joints` mirrors that order for copies.
- Jolt asserts on a new body faster than its velocity limits: `MakeBody` clamps (a test covers extreme values).
- The copy test was checked to fail when Jolt's state or contact cache is not restored.
- MSVC's checked iterators found a test bug GCC and Clang did not (iterators of two temporaries).

## Open
- Not verified: LuaLS over the new stubs (no lua-language-server in the container).
- World hashes are compared between runs and thread counts on one machine, not between platforms.
- GambitRuntime does not run simulations yet; a host calls `AttachPhysics` (EditorContext does).

# Review (running log)
Done:
1. `CollideConnected` (a `GroupFilter` over the jointed pairs, `Internal/JointedPairs.h`), joints of child entities (D-112),
   forces without a limit (D-111). Bugs fixed with regression tests: a dynamic body forced to be kinematic (mesh collider, all
   axes locked) was replaced every tick; a velocity given to a kinematic body in the tick of a `Transform` edit was lost; a
   copy made before the first tick treated edits differently; a tilted entity tilted its character's capsule.

2. Problems of physics reach `sim.run` (warnings) and `gambit test` (failure), D-113; both report lists are bounded.

To do: cost of gathering (10 000 statics: 13 ms per tick, 140 times slower
rays before the first step), sanitizers, copy stress, hostile fields, characters, LuaLS, thin cards.
