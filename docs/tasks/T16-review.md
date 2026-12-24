# T16 — points for the review

What the orchestrator checked on a rendered scene of its own (`sim.run --audio`, analysed with a separate script): two runs give the same bytes; the hash is the
same with and without sound; right is right and left is left; levels at 2, 4 and 8 m halve; no step beyond that of the wave itself at start, stop, seek, pause and
changes of volume; a hundred sounds at once stay at 0.98.

## To do
1. **D-164**: panning that leaves no ear out.
2. `clipped` of the report counts 47290 samples for a second in which the limiter held the peak at 0.98. If it counts limited samples, call it that and say how
   strongly (largest reduction in dB); an agent reads "clipped" as distortion.

## Simulation
- Everything of D-157 that a script can ask depends on the simulation alone: also when a clip is missing, reloaded with another length, or streamed.
- Copies in the middle of fades, crossfades and loops; `Persist` with two scenes, with a handle kept by a script across `LoadScene`; old handles after
  their sound has ended or its number is used again; a thousand one-shots in a tick; times after hours (precision, D-118).
- Pitch and loops shorter than a tick; `AudioFinished` exactly once; sources on disabled, destroyed, reparented entities; edit mode is silent.

## Mixer
- Sounds in the tenth of a second in which they start, end and lose their voice; voices that swap back and forth between two equally loud sounds.
- Limiter: how it sounds with bass and with a single loud shot (pumping, distortion of its instant attack): measure harmonics of a 60 Hz tone 6 dB over; if it is
  bad, give it a few milliseconds of look-ahead.
- Resampling quality: images and aliases of a tone of 10 kHz at 22.05 kHz files and at pitch 2.
- A listener that turns quickly, teleports, or is a child of a scaled entity; Doppler of teleports; equal positions; coordinates that are not finite.
- Streams: many at once, seeks near the end, loops of a few samples, disk errors in the middle; the ring running dry is silence, not noise.
- Device: format changes, zero channels, lost while closing, closing while a callback runs (thread sanitizer), a game that hangs for a second.

## Files
- Damaged files of all four formats again, longer than the implementer ran, under the sanitizers, also with UBSan for the engine's part. Lengths that headers lie about.
- The patch of miniaudio is minimal and says what it does; the licence table is complete.

## Later tasks
T17/T18: `UI` bus and sounds of buttons. T20/T21: who owns `AudioOutput` in play mode, listening to clips in the browser. T23: player volumes, `.meta` and streaming from packs.
