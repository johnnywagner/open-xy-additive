# Testing Additive on an OP-XY

Checks to run on a device with a firmware that includes Additive, from top to bottom, in one project:
each section leaves the project ready for the next. To run only some sections, set up what their first
line says. Host tests (`python ../open-xy/sdk.py test --machine .`) don't replace these: they can't hear
the sound or see the screen.

Report a failure with the section, the line and what you saw. A photo of the screen helps.

Note the SDK commit and firmware each full pass used.

## Setup

- Use a compatible staging base with [`additive.xymod`](https://github.com/etcetc000/open-xy/blob/staging/docs/loadable.md)
  enabled. Record its checksum and keep the same project layout through the comparison.
- Create a new project, **plain**, without Additive: give track 1 a stock sound of its own and save it.
  Later steps load it as a project that never had the machine.
- Create another new project, **qa**, for the pass: don't use a project you care about.
- Track 1: Additive (Shift + M1 on track 1, then choose it), with one note on step 1 lasting a whole
  bar, so it sounds all the time while the sequencer plays.
- Press play, and leave it playing unless a step says otherwise.

## Firmware basics

- [ ] The OP-XY boots, and stock engines, effects, the sequencer and project save/load work
- [ ] Additive is in the engine list of tracks 1-8 (Shift + M1 there), under its name, and in no other
      track's list

## Its page and controls

- [ ] Select this track on M1 and switch between two tracks using this synth. On each selection,
      the thread extends from the centre and settles at the Plasma level. The header stays still.
- [ ] The entrance ends within 0.2 seconds. Notes and knob turns work during it and do not
      restart it. With reduced motion enabled, the finished pose appears immediately.

- [ ] Play a single note, then a fast run and a chord. The white beam and six shades merge smoothly.
      Turn Twin from 00 past 50 while the beam is on screen. After the glow fades, check that the
      thread follows Plasma and that a new note brings the beam back immediately.

- [ ] Switch between Prism and this page. Compare the label and digit baselines at 00, 09, 10 and 99.
      Check for clipping at the bottom of the bar and for duplicate text.
- [ ] Open an older project with this synth. Confirm all four values, locks and the init preset before saving a copy.

- [ ] Each control (smear, growl, twin, plasma) through its whole range, both directions: the sound follows, with no clicks, jumps or
      silence at the ends; the screen follows it and shows its 00..99 value
- [ ] Fast turns: the value keeps up, no flicker or slowdown
- [ ] The page while playing and while stopped, and after leaving it and coming back: nothing stale,
      missing or drawn twice
- [ ] Every key across the keyboard's octaves starts a note at its pitch, and releasing it ends the note;
      no note gets stuck, also after long holds
- [ ] Chords and fast repeated notes: every note sounds and ends
- [ ] M2 and M3 (envelope and filter) change the sound as on a stock engine

## Parameter locks

- [ ] Lock each control on a step (hold the step, turn the knob): it plays on that step, and the page
      shows the lock while the step is held
- [ ] Several locks on one step, and locks on neighbouring steps: each plays as written
- [ ] Clear the locks: the control plays its own value again

## LFOs

- [ ] The track's LFO (M4) lists the machine's controls by their names, and moving one of them is heard,
      stopped and playing
- [ ] Sweep Plasma across its range with a 16 Hz square LFO. Listen for distinct pulses at C4 and C5.
      Check C2 for missed pulses and listen for clicks at each transition.
- [ ] Move Twin through 50, repeat notes with Growl high and compare the attack with modulation off.
      Try low chords and pitch bends around MIDI note 49 with Twin above 50. Listen for dropouts.
- [ ] Rate, depth and shape behave as on a stock engine; turning the LFO off stops the movement

Then turn the LFO off.

## Patterns, scenes and songs

- [ ] Give the track a second pattern with different values: each pattern keeps its own
- [ ] Copy a pattern: the copy holds the same values, and changing one leaves the other alone
- [ ] Switch between the patterns while playing and while stopped: the sound and the page follow at once
- [ ] Make scenes 1 and 2 with the two patterns, and a song of scene 1 then scene 2, looping: each scene
      plays its own values from its first bar, on every pass

Then play scene 1.

## Presets

- [ ] Shift + track key lists presets: Additive's are listed where they belong, and choosing one sets its
      values
- [ ] Save the track's sound as a preset, change it, load the preset: the saved values come back
- [ ] A stock preset loaded on a track holding Additive (and the reverse) gives what it says, with no stray
      values

## Mute

- [ ] Mute the track (hold aux and press the track's key): it's silent, with no click or tail left behind;
      unmute: it plays as before
- [ ] The same from the mixer
- [ ] Muted in scene 2 only: switching between scenes 1 and 2 mutes and unmutes it

Unmute it everywhere.

## Additive's own checks

- [ ] Low (C1) and high (C7) notes play in tune; a pitch bend glides smoothly, also across about 139 Hz (C#3), where the
      wavetable changes size
- [ ] smear 53, growl 99, twin 00, plasma 96 on a low note: loud but not clipped or harsher than its neighbours (a power
      sum that once overflowed there)
- [ ] Hold a note with every knob still for a minute, then turn one: it sounds throughout
- [ ] Eight-note chords and fast repeated notes play without dropouts or clicks
- [ ] Every control at full, on loud notes: no clipping
- [ ] Create a new project and put Additive on a track: it starts from its saved sound (knobs, envelope, volume)
- [ ] Additive on six tracks at once, playing chords: no dropouts

## Saving and loading

- [ ] Save **qa**, power off and on, load it: the machine is there with every value as you left it, on
      each pattern
- [ ] Change a value, wait a few seconds and power off without saving: the OP-XY starts normally, and
      **qa** loads as last saved
- [ ] Load **plain**: track 1 has its own sound, nothing of **qa** shows. Load **qa** again: all back
- [ ] While playing, load **plain** and then **qa** again: nothing freezes, no stray values
- [ ] Create a new project: put Additive on a track; it starts at its defaults
- [ ] On a firmware without Additive, open **qa**: it loads, and the rest of the project plays

## CPU

- [ ] Follow [hardware profiling](https://github.com/etcetc000/open-xy/blob/staging/docs/profiling.md):
      build the committed machine into the firmware with `--profiling on --sweep on`.
      Collect the full control sweep and keep the readout with the measured commit.
      A separate `--loadable additive --loadable-preload` run measures only the midpoint for comparison.
- [ ] Run `sdk.py profile report`: inspect both average CPU (`block_percent`) and worst observed block
      CPU (`peak_percent`), and the workload that produced the spike; a heaviest-setting average is not a peak
- [ ] Before submitting, copy the complete generated `cpu` member into the catalog entry; resolve clipped
      or invalid peaks rather than omitting them. Hardware evidence still pending means submission is not ready

## In the builder

Once the machine's catalog entry is merged and released (the beta site from `staging`, open-xy.com from
`main`; see [submitting a machine](https://github.com/etcetc000/open-xy/blob/staging/docs/catalog.md#submit-a-machine)):

- [ ] The machine list shows Additive as Community, with its name, maintainer and description
- [ ] Filtering by its kind (synths) lists it, and filtering by the other kinds doesn't
- [ ] Searching its name, and each of its keywords, finds it; its details panel lists its keywords, and
      clicking one lists it among that keyword's machines
- [ ] Choosing it builds a firmware that includes it, and that firmware passes
      [Firmware basics](#firmware-basics)

## Known limits

Not failures, but worth confirming they haven't changed.

- A note sounds from its 11th block (about 14.5 ms; its 15th, about 20 ms, under about 139 Hz): its first wavetable is
  built over the blocks before.
- Building a new table from idle takes about 35 ms at C2, 22 ms at C4 and 13 ms at C5. Allow another
  5.8 ms for the fade. A moving control can wait until the next build. Fast LFOs can skip pulses in the bass.
- Velocity: the SDK doesn't pass a synth its note velocity yet, so every note plays at velocity 0.8. The machine already defines the optional `note()` hook ([etcetc000/open-xy#361](https://github.com/etcetc000/open-xy/pull/361)) and will follow velocity once the SDK calls it. The OP-XY's own velocity gain still sets the level.
- Level: the voice is rendered at full scale (declared `outputPeakQ31`), not the half scale the SDK suggests, to sit at the level of stock's engines.
