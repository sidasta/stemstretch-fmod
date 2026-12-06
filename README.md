# StemStretch for FMOD

An FMOD Studio plug-in instrument that runs a Paulstretch-style spectral stretch at runtime. It
takes a short stem (embedded in the bank) and plays it slowed down by up to 100×, with no
pre-rendered audio and no restarts.

This is the **spike**. The engine is the classic single-window Paulstretch (random-phase STFT,
Hann window, hop W/4) with StemStretch's stereo width control. The richer StemStretch engine
(multi-resolution bands, harmonic focus) comes later.

## Status

| Goal | Result |
| --- | --- |
| Runs in FMOD as a generator (0 in, stereo out) | Yes. 120 s of output renders in about 1.7 s, so real time costs roughly 1–2% of one core per instance. |
| Sounds like the StemStretch reference | Level matches the source to within 0.1 dB. Spectrum is within 2 dB of the Python reference below 12 kHz. Width 0 gives L/R correlation 0.72, the same as the reference. |
| Stem carried in the bank via a Studio data parameter | Yes. The WAV is added as a `DataFile` asset and referenced from the instrument's **Source** parameter. |
| Bank builds from the command line | Yes (`tools/make_test_project.ps1`). |
| No restarts with loop regions or sustain points | Yes. Played from the bank for 40 s, the output matches `harness core` sample for sample (correlation 1.000, 0.0 dB) after 128 ms of start latency. |
| Loads in Unreal (editor and packaged) | **Not yet run.** The plug-in loads in the same FMOD 2.04 runtime VP ships (the harness links VP's `fmod_vc` libs). The Unreal steps are below. They need a windowed run, which was deferred while the PC was in use. |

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
harness core   <plugin.dll> <source.wav> <out.wav> <seconds> [stretch] [width] [window]
harness studio <plugin.dll> <bank dir> <event path> <out.wav> <seconds>
```

Both commands render offline through FMOD's NRT wav writer:

- `core` drives the DSP directly.
- `studio` loads the banks and plays an event.

`tools/compare.py` renders the StemStretch Python reference and compares it with a render. It
reports level, L/R correlation and third-octave spectra.

`tools/make_test_project.ps1` scripts a Studio project from nothing:

1. Creates the project.
2. Copies in the plug-in and a stem.
3. Runs `studio/populate_test.js`, which creates three events: a loop region with async and sync
   instruments, and a sustain point.
4. Builds the Desktop banks.

## Parameters

| # | Name | Range | Default | Notes |
| --- | --- | --- | --- | --- |
| 0 | Source | data | — | A WAV: 16/24/32-bit PCM or float, any rate (resampled), mono or stereo. |
| 1 | Stretch | 1–100 | 8 | Playback speed is 1/Stretch. |
| 2 | Window | 0.02–4 s | 0.25 | Rounded up to a power of two in samples. |
| 3 | Width | 0–1 | 1 | 0 = shared phase (narrow), 1 = independent phase per channel. |
| 4 | Seed | 0–1000000 | 1 | Same seed, same output. |
| 5 | Position | 0–36000 s | 0 | Read position in the source. Set it to resume where a stretch left off. |
| 6 | Gain | −60 to +12 dB | 0 | |

The order and names are identifiers that Studio stores in every project. Never reorder or rename
them, only append.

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
- **Each instrument instance embeds its own copy of the data.** Three events sharing one 11.5 MB
  stem gave a 34.5 MB bank. Use one instrument per stem (a single "Lounge" event with one track
  per stem, for example), not the same stem on many events. An `AudioFile` asset might be
  shareable as `referenceableData` (it would go through the bank's normal sample data); that is
  untested.

## Using it in Unreal (VP)

Not done yet. These steps come from the FMOD Unreal plug-in source (`FMODStudioModule.cpp`,
`FMODStudio.Build.cs`):

1. Copy `stemstretch.dll` to `Plugins/FMODStudio/Binaries/Win64/`.
2. Add it to the FMOD settings in `Config/DefaultEngine.ini`:
   ```ini
   [/Script/FMODStudio.FMODSettings]
   +PluginFiles=stemstretch
   ```
   The module loads every listed plug-in when it creates each Studio system. That covers the
   editor's auditioning and editor systems and the game's runtime system.
3. Packaging picks it up from the same list. `FMODStudio.Build.cs` reads `PluginFiles` and adds
   each DLL as a runtime dependency, so it is staged beside `fmod.dll`.
4. Check the log for `Loaded plugin stemstretch`. Commandlets and `-nosound` runs skip FMOD
   entirely, so this needs a real (windowed) editor or game run.

## Next steps

1. **Unreal check:** do the four steps above in a VP task branch, auditioning in the editor and
   then playing in a packaged build.
2. **Compressed source:** decode Ogg Vorbis (stb_vorbis) so the embedded stem is about a tenth of
   the size.
3. **Full engine port:** add multi-resolution bands and harmonic focus. HPSS and key detection
   stay offline in StemStretch and ship as per-stem settings.
4. **StemStretch "Export for FMOD":** have the app write each kept stem (trimmed, as Ogg) plus its
   settings, ready to drop into Studio.
5. **VP integration:**
   - A Lounge bank with one track per stem.
   - An `Area` parameter for the mix per location.
   - Position driven from the game clock, so music resumes where it was instead of restarting.
