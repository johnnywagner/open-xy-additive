# Additive

Up to 256 harmonics shaped into a wavetable, with a front sweeping through them.

A synth for the OP-XY, built with the [Open-XY SDK](https://github.com/etcetc000/open-xy) (machine ID `additive`).
Plain fixed-point C++, four controls, its own drawn screen in greys.

## Controls

| Control | What it does |
| --- | --- |
| smear | The source: saw, square, a narrowing pulse, a hard-sync sweep, then prime-numbered harmonics only. (Labelled shape before v1.1.1; its id is still `shape`, so presets and projects keep its value.) |
| growl | A resonant bump swept up the harmonics; above 50 a second, vowel-like bump and a short "yow" bite at each note. |
| twin | Notches through the harmonics; above 50 a detuned second read (a reese) beating locked to the note. |
| plasma | A front through the harmonics: few at 00, each flashing as the front passes, all of them at 99. |

It starts from a saved sound: the controls' defaults (Shift + M1) and the init preset's amp envelope and volume
(`machine.json` `presetDefaults`, `presets/default.json`).

## Known limits

- A note sounds from its 11th block (about 14.5 ms; its 15th, about 20 ms, under about 139 Hz): its first wavetable is
  built over the blocks before.
- Moving a control starts a new wavetable immediately when idle. A build takes about 35 ms at C2, 22 ms at C4
  and 13 ms at C5. Tables crossfade over 5.8 ms. Continuous modulation waits for the next build to sample
  the controls. Fast LFOs can still skip pulses on low notes.
- Twin's detuned mix ramps across its full range in 11.6 ms. Moving a control during Growl's initial bite
  shortens the remaining bite to at most 5.8 ms.
- Velocity: the SDK doesn't pass a synth its note velocity yet, so every note plays at velocity 0.8. The machine already defines the optional `note()` hook ([etcetc000/open-xy#361](https://github.com/etcetc000/open-xy/pull/361)) and will follow velocity once the SDK calls it. The OP-XY's own velocity gain still sets the level.
- The voice spreads table construction over several blocks. Twin above 50 adds a detuned read, and the
  crossfade reads both tables. Check low chords under modulation as well as the catalog CPU sweep.
- Memory: a voice is 9,688 bytes (three wavetables of up to 1024 points and the FFT's buffers).
- Level: the voice is rendered at full scale (declared `outputPeakQ31`), not the half scale the SDK suggests, to sit at the level of stock's engines.

## Where the code comes from

The machine is exported from its author's engine source, where the six Synthlab engines (Resonator, Additive, Barcode,
Ether, Twist, Gem) are developed and tested together; `SOURCE.txt` names the commit. `engines/` and `screen/` are copies:
keep any change mechanical, so `tests/` (the engine's golden hashes) still passes, or propose it upstream.

| Path | What it is |
| --- | --- |
| `engine.cpp`, `core.h` | The SDK callbacks around the engine: pitch to note, a seed a note, the velocity hook |
| `engines/` | The engine: fixed-point code and tables |
| `screen/`, `display.*`, `panel.svg.fragment` | The screen |
| `definition.json`, `machine.json`, `presets/` | Controls, resources and the starting sound |
| `tests/sound.cpp` | Golden hashes, and that the machine plays exactly the engine across keys C1 to C7 within its peak |
| `tests/header.cpp` | Label text, readout positions and values on both sides of each control boundary |
| `tests/retrigger.cpp` | Repeated notes, bends, changing controls and voice reuse |

## Machine file

This revision uses SDK 2.0 and definition schema 2. The saved control IDs, slots and init preset stay compatible
with the previous release. The screen owns its text so the vertical correction stays local to this synth.

To include the [loadable machine](https://github.com/etcetc000/open-xy/blob/staging/docs/loadable.md)
in a staging build, add `--loader-base --machine . --loadable additive` to the SDK build options from this directory.
The result is `candidate/open-xy/modules/additive.xymod`. Keep the layout from the target installation.
The loader base and its registration files are separate from the module.

## Develop

Keep the SDK beside this repository as `../open-xy`, on `staging`.

```sh
python ../open-xy/sdk.py test --machine . --cxx clang++ --host-cxx g++
python ../open-xy/sdk.py preview --machine . --out ../previews/additive-001
python ../open-xy/tools/serve_harness.py --preview ../previews/additive-001
```

The workflow in `.github/workflows` runs the same checks on Linux and checks the native build and standalone
`.xymod` on Windows. Both jobs use the pinned staging commit (`OPEN_XY_REF`).

## Hardware

[QA.md](QA.md) is the device checklist. The catalog's CPU readout comes from the SDK's
[hardware profiling](https://github.com/etcetc000/open-xy/blob/staging/docs/profiling.md) on the tagged release
commit. Keep firmware and stock content outside this repository.

## Licence

MIT, see [LICENSE](LICENSE).
