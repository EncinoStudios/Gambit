# Audio

Sound effects and music: components and scripts in the simulation, a mixer that follows it. Decisions: D-157 to D-163.

## Two halves

**Playback is simulation state.** What plays, and where in its clip it is, is part of the world: it advances with the
fixed tick, is hashed, copied and replayed, and is the same with a sound device, without one and with `--no-audio`.
Scripts see only this half.

**The mixer makes what you hear.** After the ticks of a frame it takes a copy of what plays and follows it: it starts,
moves and ends voices, and jumps when it is more than 0.1 s from the simulation. A host that runs a game keeps an
`AudioOutput` next to its world and calls `Update(world, paused)` once a frame. While the simulation is paused nothing
is heard, and single steps make no noise. A device that is missing or lost changes nothing in the game; the mixer looks
for one again every two seconds.

## Clips

WAV, FLAC, MP3 and Ogg Vorbis files of the project are `Audio` assets: mono or stereo, 4 to 192 kHz, at most 4 hours.
Damaged files and ones that would not fit the memory budget are refused with a reason. `asset.info` shows format, rate,
channels, frames, duration, loop points and gain.

Import settings (`.meta`, or `asset.import --importSettings`):

| Setting | Meaning |
|---|---|
| `Streaming` | Decode while playing instead of when loading. Default: clips longer than 10 s |
| `LoopStart` | The frame of the file a loop goes back to (default 0) |
| `LoopEnd` | The frame after the last one of a loop; 0 (default): the end of the file |
| `Gain` | Linear factor, 0 to 16 (default 1) |

Loop points are exact to the sample, also in streamed clips. Sounds that do not loop play the whole file, and a loop
starts at the beginning of the file and goes around between the points.

**Prefer Ogg Vorbis (or WAV/FLAC) for loops.** MP3 files have silence at their start and end that the format adds: a
looped MP3 has a gap unless `LoopStart` and `LoopEnd` cut it off.

## Components

`AudioSource` plays a clip for its entity:

| Field | Meaning |
|---|---|
| `Clip` | The `Audio` asset |
| `Playing` | Default true: a source starts when the simulation does |
| `Time` | Seconds within the clip |
| `Loop` | Go around between the loop points |
| `Volume`, `Pitch` | Linear volume; pitch is how fast `Time` runs, above 0 |
| `Bus` | `Master`, `Music`, `SFX` (default), `Voice`, `UI` |
| `Spatial` | Heard from the entity's place (needs a `Transform`); otherwise the same everywhere |
| `DistanceModel`, `MinDistance`, `MaxDistance`, `Rolloff` | How it gets quieter |
| `Doppler` | How much movement changes the pitch; 0: not at all |
| `Priority` | 0 to 255; higher is kept when there are more sounds than voices |

`AudioListener` is where the world is heard from. Without an active one it is the primary camera. With two, the one
with the smaller UUID counts and the world reports a problem.

The distance `d` is taken between `MinDistance` and `MaxDistance` before these gains:

| Model | Gain |
|---|---|
| `None` | 1 |
| `Inverse` | `Min / (Min + Rolloff * (d - Min))` |
| `Linear` | `1 - Rolloff * (d - Min) / (Max - Min)` |
| `Exponential` | `(d / Min) ^ -Rolloff` |

Panning has equal power: a mono sound straight ahead is 0.707 on each side, one to the right is 1 on the right. A stereo
clip on a spatial source is mixed to mono first. A sound that is not spatial plays its channels as they are, a mono one
on both.

## Scripts

```lua
Audio.Play(radio, 0.5)                      -- the AudioSource of an entity, fading in
Audio.Stop(radio, 2)                        -- also Pause, Resume, Seek(radio, seconds)

local shot = Audio.PlayOneShot("Assets/Audio/Hit.wav", { Position = point, Volume = 0.8, Pitch = 1.2 })
shot:SetVolume(0, 1)                        -- also Stop, Pause, Resume, Seek, SetPitch, SetPosition

Audio.PlayMusic("Assets/Audio/Night.ogg", { Fade = 3, Persist = true })  -- crosses over from what plays
Audio.SetBusVolume("Music", 0.3, 1)         -- also GetBusVolume, GetDuration(clip), StopAll(bus?, fade?)

for _, event in ipairs(world:Events("AudioFinished")) do ... end  -- Entity, Clip, Sound (the handle's Id)
```

- Sounds without an entity end with their scene unless they `Persist`.
- A sound does not advance in the tick it starts in. A source that reaches its end has `Playing = false` and `Time = 0`.
- `Pitch` must be above 0 and at most 16: nothing plays backwards.
- A source that is disabled is silent and keeps its `Time`; one whose clip cannot be loaded waits, and the world reports
  it (`sim.run` warnings, failed Lua tests).

Footsteps follow the markers of the walk clip (`docs/guides/Animation.md`):

```lua
for _, event in ipairs(world:Events("AnimationEvent")) do
    if event.Name == "Footstep" then
        Audio.PlayOneShot("Assets/Audio/Step.wav", { Position = event.Entity:WorldPosition() })
    end
end
```

## Mixing

Each bus is mixed on its own and plays into `Master`, which ends in a limiter that keeps the output below full scale.
Every change of volume, start, stop and jump takes 5 ms, so none clicks. At most `MaxVoices` sounds are mixed, chosen by
priority and then loudness; the others are silent and are at the right place when they come back.

Project settings (`Audio` in the `.gproject`):

| Setting | Default |
|---|---|
| `MaxVoices` | 64 (at most 256) |
| `MasterVolume`, `MusicVolume`, `SFXVolume`, `VoiceVolume`, `UIVolume` | 1 |
| `DopplerFactor` | 1 |
| `SpeedOfSound` | 343 (units per second) |

The player's own volumes (`AudioOutput::SetPlayerVolume`) multiply on top and are invisible to scripts.
`--no-audio` (`ApplicationSpecification::EnableAudio`) turns mixing off.

`Projects/FeatureTest/Scenes/Audio.gscene` (scripts in `Scripts/Sound.lua`) has all of it: music that crosses over,
footsteps of the walking rig and a humming source that passes the listener.

## Listening without ears

`sim.run` with `audio` writes what a run sounds like to a `.wav` file of the project (48 kHz, 16-bit stereo) and
reports peak, loudness (RMS in dBFS) and the frames the limiter turned down, for the whole run and each second:

```bash
gambit sim run --ticks 600 --audio Captures/Run.wav
```

The same scene gives the same file on every run on a machine.
