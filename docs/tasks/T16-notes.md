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
- [x] e) FeatureTest scene, guides, API docs, cost, ROADMAP `review`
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

## Cost (Release, GCC 13, 4 vCPU cloud machine; `Audio: a thousand sources and sixty-four voices (scale)`)
- Simulation, 1000 playing sources: 0.25 to 0.36 ms a tick (`AudioWorld::Advance`).
- Mixer, 1000 sources: 0.2 to 0.3 ms to extract and update; 64 voices resampled to 48 kHz: 48 ms per second of
  output (5 % of one core).

## The FeatureTest scene by numbers (`sim.run --audio`, 8 s, analysed with a script outside the repository)
- Hum passing at 5 units/s: left and right levels within 0.0006 of pan times distance gain in all 16 windows; pitch
  334.6 to 325.5 Hz, within 0.03 Hz of the Doppler formula; largest step 0.0090 against the sine's own 0.0091.
- 16 footsteps at 0.25 s + n/2, the times of the walk clip's events, to 1 ms.
- Music: the notes of `Day` fade out and those of `Night` in from 4 s to 6 s; no step above 0.0056.
- Whole mix: peak 0.39, RMS -20 dBFS, nothing at the limiter, 19 voices started (16 steps, 2 pieces, 1 hum): the
  moving source never jumped.

## Not verified
- No sound was heard: the container has no sound hardware. A real device backend (WASAPI, CoreAudio, PulseAudio,
  ALSA) has not been opened; loss and recovery are tested with miniaudio's null device, which reports only a stop.
- `AudioOutput` has no caller besides tests (no play mode exists yet).
