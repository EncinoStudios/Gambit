# T13 notes (running log)

## State
- Checkpoint 1 and the sync/step/write-back/contact part of checkpoint 2: done, tested.
- Queries, joints, characters, World::Copy support, debug draw: written, not yet tested.
- Next: tests for queries/commands/joints, characters, copy + determinism + scale, then Lua, FeatureTest, guide.

## Facts
- Jolt 5.6.0 as the own target `gb_jolt` (ThirdParty/CMakeLists.txt): 52 s with GCC Debug on 4 jobs.
- `ContactCollector` runs on job threads; records are sorted by content before use.
- Jolt fills a removed constraint's slot with the last one; `Impl::Joints` mirrors that order for copies.
