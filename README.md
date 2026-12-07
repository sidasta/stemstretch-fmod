# StemStretch for FMOD

An FMOD Studio plug-in instrument that runs a Paulstretch-style spectral stretch at runtime. It
takes a short stem (embedded in the bank) and plays it slowed down by up to 100×, with no
pre-rendered audio and no restarts.

Version 0.4 has the same engine as the [StemStretch](https://github.com/sidasta/StemStretch) app's offline
renderer, reads Ogg Vorbis stems, and renders ahead on a worker thread so the mixer never waits on it:

- Paulstretch's random-phase STFT (Hann window, hop W/4).
- StemStretch's stereo width.
- Multi-resolution bands: three bands, each with its own window.
- Low and high cut.
- Harmonic focus on a key, or on the chords playing in the song.
- Ogg Vorbis sources, kept compressed in memory and decoded a block at a time round the read
  position (stb_vorbis, public domain, in `third_party/`).

"VP" below is the Unreal Engine game this was built for; its FMOD Unreal plug-in supplies the FMOD headers
and libraries in the build command.

The harmonic/percussive split and key detection stay offline: StemStretch's **Export for FMOD**
does them and writes the results into what it exports.

## Status

| Goal | Result |
| --- | --- |
| Runs in FMOD as a generator (0 in, stereo out) | Yes. Real time costs about 1–2% of one core per instance in classic mode and about 4% with multires (120 s renders in 5.2 s). A whole six-stem song takes about a quarter of one core. |
| Sounds like the StemStretch reference | Yes, in classic, multires and key-focus modes. Level matches the source to within 0.1 dB, and the spectrum is within 2.2 dB of the Python reference below 12 kHz. Width 0 gives L/R correlation 0.72, the same as the reference. v0.2's classic mode is bit-identical to v0.1. |
| Focus does what it should | Key focus on D major raised the energy within 15 cents of a pitch from 78% to 83%. The strongest pitch classes became the key's. Chord focus raised it to 85%. |
| Compressed stems | Ogg Vorbis (v0.3). A whole six-stem song's bank went from 120.6 MB (ADPCM) to 16.8 MB. Stretched output differs from the lossless stem's by about 35 dB (correlation 0.9999), at 48 and 44.1 kHz and past the loop point. Memory for a 7-minute stem is 32 MB, against 322 MB for WAV, and the whole song plays in 94 MB. CPU is unchanged. IMA ADPCM WAV (4:1, 26 dB) still works. |
| Stem carried in the bank via a Studio data parameter | Yes. The WAV is added as a `DataFile` asset and referenced from the instrument's **Source** parameter. |
| Bank builds from the command line | Yes (`tools/make_test_project.ps1`). |
| No restarts with loop regions or sustain points | Yes. Played from the bank for 40 s, the output matches `harness core` sample for sample after 128 ms of start latency: correlation 1.000 in all three bands (v0.2), and 0.0 dB (v0.1). |
| No dropouts in real time | Yes, from v0.4. Up to v0.3 each frame was computed in FMOD's mixer: a frame of a big window (2 s is a 131072-point FFT; multires's low band is 65536) cost about 20 ms, which overran a 10.7–21 ms mix block once per hop, heard as a scratchy cut every ~0.7 s on the bass of a real export. v0.4 renders a quarter of a second ahead on a worker thread per instance and the mixer only copies: its worst process call in real time went from 20.8 ms to under 0.1 ms, with no gaps. Output is sample-identical to v0.3 apart from a start a block or two later. |
| Scripted control from game parameters | Yes. StemStretch's export adds `SongPosition` (automating every stem's Position) and `<Stem>Volume` (track volume with a Seek modulator). From a bank built from the export: the start at 60 s matches `harness core` from 60 s sample for sample, a jump to 120 s mid-play gives the 120 s material (spectral similarity 0.995, against 0.954 for carrying on), and a volume change fades in over 2 s. |
| Loads in Unreal (editor and packaged) | Yes, on VP branch `task/SS.1`, 2026-12-07. It loads into the editor's auditioning system and a packaged Development game's runtime system, and a looped event plays through it (about −23 dBFS). The package's smoke checks pass. |
| StemStretch's Export for FMOD | Yes. A fresh Studio project built from the export compiles, and its six-stem event plays headless with each stem's settings. |

## Build

Needs Visual Studio 2022, CMake and Ninja. The FMOD headers and import libraries come from any
FMOD 2.04 install; the paths below use VP's copy of the FMOD Unreal plug-in.

```powershell
cmd /c '"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" && cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DFMOD_API_DIR=..\VP\Plugins\FMODStudio\Source\FMODStudio\Public\FMOD -DFMOD_LIB_DIR=..\VP\Plugins\FMODStudio\Binaries\Win64 && cmake --build build'
```

Outputs:

- `build/stemstretch.dll`: the plug-in.
- `build/harness.exe`: the test harness. It is built only when `FMOD_LIB_DIR` is set.

## Test harness

```text
harness core   <plugin.dll> <source.wav> <out.wav> <seconds> [stretch] [width] [window] [Name=value ...]
harness studio <plugin.dll> <bank dir> <event path> <out.wav> <seconds> [Name@seconds=value ...]
```

Both commands render offline through FMOD's NRT wav writer (the plug-in notices the mixer running
faster than real time and waits for its worker, so nothing is dropped):

- `core` drives the DSP directly. Any other parameter can be set by name, for example
  `Multires=0`, `Focus=0.8` or `FocusMode=0 Tonic=2`.
- `studio` loads the banks and plays an event. `Name@seconds=value` sets an event parameter at a
  time, for example `SongPosition@10=120 BassVolume@6=1`.
- With `STEMSTRETCH_REALTIME=1` set, `core` runs FMOD's mixer in real time instead (no-sound
  output, 512-frame blocks), times every `process` call of the plug-in, and checks what was played
  for gaps (runs of 64+ silent frames). It prints the worst call and how many took over 2 ms. The
  WAV it writes is what the mixer played.

`tools/compare.py` renders the StemStretch Python reference with the same settings and compares
it with a render: level, L/R correlation and third-octave spectra. It takes `--multires`, and
`--focus F --tonic N [--minor]`.

`tools/make_test_project.ps1` scripts a Studio project from nothing:

1. Creates the project.
2. Copies in the plug-in and a stem.
3. Runs `studio/populate_test.js`, which creates three events: a loop region with async and sync
   instruments, and a sustain point.
4. Builds the Desktop banks.

## Parameters

| # | Name | Range | Default | Notes |
| --- | --- | --- | --- | --- |
| 0 | Source | data | — | Ogg Vorbis; a `.sstem` (StemStretch's export: Ogg Vorbis plus chroma); or a WAV (16/24/32-bit PCM, 32-bit float or IMA ADPCM). Any rate (resampled), mono or stereo. WAV is decoded in full when it loads; Vorbis is decoded as it plays. |
| 1 | Stretch | 1–100 | 8 | Playback speed is 1/Stretch. |
| 2 | Window | 0.02–4 s | 0.25 | Rounded up to a power of two in samples. Used only when Multires is off. |
| 3 | Width | 0–1 | 1 | 0 = shared phase (narrow), 1 = independent phase per channel. |
| 4 | Seed | 0–1000000 | 1 | Same seed, same output. |
| 5 | Position | 0–36000 s | 0 | Read position in the source. Set it to resume where a stretch left off. |
| 6 | Gain | −60 to +12 dB | 0 | |
| 7 | Multires | bool | On | Three bands split at 220 Hz and 2.4 kHz (an octave-wide, power-complementary crossover). Windows of about 1.6, 0.6 and 0.2 s, each rounded to the nearest power of two. |
| 8 | LowCut | 0–2000 Hz | 0 | 4th-order Butterworth magnitude; 0 = off. |
| 9 | HighCut | 0–20000 Hz | 0 | 4th-order Butterworth magnitude; 0 = off. |
| 10 | Focus | 0–1 | 0 | Pulls bins away from the pitch classes down, then restores each frame's power. Fades out above 5 kHz. |
| 11 | FocusMode | Key / Chord | Chord | Chord follows the chroma at the read position. |
| 12 | Tonic | C–B | C | For Key. |
| 13 | Scale | Major / Minor | Major | For Key. |
| 14 | FocusCents | 5–100 | 30 | Width kept round each pitch. |

The order and names are identifiers that Studio stores in every project. Never reorder or rename
them, only append. An instance made for an older version has a prefix of the list.
`studio/populate_test.js` and VP's `Tools/Audio/add_stemstretch_test.js` share one parameter
list, and append whatever an existing instance lacks.

**Chroma for chord focus.** A WAV may carry an `ssch` chunk, and so may a `.sstem`, which is a
RIFF file of form `SSTM` holding an `ogg ` chunk (the Ogg Vorbis stream) and the `ssch` chunk:

- u32 version (1)
- f32 hop in seconds
- u32 count
- count × 12 f32 values

StemStretch's export writes the whole song's chroma into every stem, so a stem's focus follows the
song's chords, not only its own notes. Without the chunk, the plug-in measures the stem's own
chroma when it loads.

## What Studio needs (learned the hard way)

- **Placed instances must match the plug-in exactly.** If a scripted instance is wrong, the bank
  build fails with "missing … or not compatible with placed instances". To avoid that:
  - Give `pluginParameters` in declaration order.
  - Give `IntPluginParameter` the plug-in's own `minimumValue` and `maximumValue`.
  - Give each float a `curve` string: `{(0.000000,min)(1.000000,max)}`.
- **Float mappings are linear.** All the float parameters use `FMOD_DSP_PARAMETER_FLOAT_MAPPING_TYPE_LINEAR`, so the curve is the
  plain two-point line above.
- **`isAsync` is decided by the plug-in's design.** A generator instrument behaves the same either
  way: async and sync renders were identical.
- **No `console` in `.plugin.js`.** Studio's script host fails with "cannot read property 'apply'
  of undefined".
- **Data goes through a `DataFile` asset.** Putting an ArrayBuffer straight into the parameter's
  value doesn't persist. A `DataFile` whose `assetPath` is relative to the project's `Assets`
  folder does, set as the parameter's `referenceableData`.
- **Keep `DataFile`s at the root of `Assets`.** A path in a subfolder (`Lounge/x.wav`) is dropped
  when the project saves, and the build then fails with a conflicting-settings error.
- **Each instrument instance embeds its own copy of the data.** Three events sharing one 11.5 MB
  stem gave a 34.5 MB bank. Use one instrument per stem (a single "Lounge" event with one track
  per stem, for example), not the same stem on many events. An `AudioFile` asset might be
  shareable as `referenceableData` (it would go through the bank's normal sample data); that is
  untested.

## Using it in Unreal (VP)

Done on VP branch `task/SS.1`; VP's `Audio/README.md` has the details.

1. Copy `stemstretch.dll` to `Plugins/FMODStudio/Binaries/Win64/`. For Studio and bank builds,
   also copy it and `stemstretch.plugin.js` to the Studio project's `Plugins/`.
2. Add it to the FMOD settings in `Config/DefaultEngine.ini`:
   ```ini
   [/Script/FMODStudio.FMODSettings]
   +PluginFiles=stemstretch
   ```
   The module loads every listed plug-in into each Studio system: the editor's auditioning and
   editor systems, and the game's runtime system.
3. Packaging picks it up from the same list. `FMODStudio.Build.cs` reads `PluginFiles` and stages
   each DLL beside the FMOD libraries.
4. The log shows `Loaded plugin stemstretch`. `-nosound` and commandlets skip FMOD entirely, but a
   headless editor (`UnrealEditor-Cmd -nullrhi` without `-nosound`) does load it.

## Next steps

1. **Bank size, further.** Vorbis took a six-stem song to 16.8 MB. Beyond that:
   - Mono for stems that don't need their panning: StemStretch's Export for FMOD does this for
     bass by default (a per-stem setting).
   - Export only the stems a scene keeps: the export leaves out muted, disabled and empty stems.
   - Trim each stem to the passage that's wanted.
   A `Position` jump now decodes on the worker thread, not in the mixer, and is heard after the
   quarter-second lead, like any parameter change.
2. **VP integration:**
   - A Lounge bank with the chosen song's stems.
   - An `Area` parameter for the mix per location.
   - Position driven from the game clock, so the music resumes where it was instead of
     restarting.
3. **Studio deck check.** The `.plugin.js` layout (dials, Multires button, drop-downs) hasn't been
   seen in Studio's GUI yet. Headless builds don't draw it.
