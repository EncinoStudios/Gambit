# T16 notes (audio)

Running log of the implementation of `T16.md`. Newest state at the top of each list.

## Status
- [x] a) third party (libogg 1.3.6, libvorbis 1.3.7, miniaudio 0.11.25), `tools/gen_test_audio.py`, `AudioClip`,
  hostile files
- [x] b) simulation: components, `AudioWorld`, `AudioSystem`, events, problems, copies and hashes, script API, Lua
  tests. Committed together with a).
- [x] c) mixer: extraction, pulled rendering, buses, spatial, voices, limiter, streaming, tests on samples (D-162,
  D-163)
- [x] d) real and null device (`AudioOutput`), loss and recovery, `--no-audio`, `sim.run` with sound
  (`AudioRecorder`), project settings; thread sanitizer (clang, `Audio: *`): no reports; ASan+UBSan after d): clean
- No executable runs a game interactively yet (the runtime and the editor have no play mode), so `AudioOutput` has no
  caller outside the tests; whoever adds play mode keeps one next to the world and passes
  `ApplicationSpecification::EnableAudio`.
- [ ] e) FeatureTest scene, guides, API docs, cost, ROADMAP `review`
- [x] ASan + UBSan (clang) over `Audio: *` after b): clean. UBSan was off for libogg and libvorbis themselves, which
  do pointer arithmetic on null and shift into the sign bit in correct files; ASan was on. Rerun after d): clean.

## Decisions of the simulation not written in D-157 (to be kept in the Audio guide)
- A sound does not advance in the tick it starts in; fades run from the tick they are asked for in.
- A source that reaches its end: `Playing = false`, `Time = 0`, event `AudioFinished`.
- A disabled source is silent and keeps its time; a source with a clip that cannot be loaded waits.
- Listener: the active `AudioListener` with the smallest UUID (two are a problem), else the primary camera, else
  the origin.
- `World::ComputeStateHash` includes world resources that say so (`IWorldResource::HashState`); a world without
  sound hashes as before.

## Third party
- miniaudio is compiled from a patched copy (D-161): dr_flac read through a null pointer after a seek in a damaged
  FLAC file, found by the hostile-file test.
