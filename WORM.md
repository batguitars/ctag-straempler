# The WORM voice: pitch, speed and how it was tested

## Pitch CV and speed

The WORM has no notes: Pitch, Pitch CV and the voice's Speed set how fast it speaks (pitch and time
together), times its own Speed (on the Source page). With V/oct at 100 % a volt is an octave, and **0 V is normal
speed** (since 2026-12-23, the user's decision; before, +2 V was, as it is for a sample).

| Pitch CV | Speed 100 % | Speed 400 % |
|---|---|---|
| -1 V | 1/2x | 2x |
| 0 V (nothing patched) | 1x (normal) | 4x |
| +1 V | 2x | 4x |
| +2 V | 4x | 4x |

- **With nothing patched into its Pitch CV input the module reads 0 V**, so without a cable the WORM
  speaks at normal speed, with Pitch CV on or off.
- A sample and the Macro Osc still play at their own pitch at +2 V: the same CV plays the WORM two
  octaves higher against its normal speed than it plays them against theirs.
- **Speed sets where 0 V is**, and its row says so in octaves, one for each volt: at 25 % (-2 oct)
  0 V plays 1/4x, +2 V normal, +4 V 4x, the same CV as a sample's, with four octaves to play upwards.
  At 100 % all above +2 V is at the limit. The voice's Pitch adds up to an octave in semitones.
- 4x is the fastest. The heavier modes stop earlier, at what the module can work out in time (NVP,
  Digitalker and Rsynth at 2x, most Votrax modes at 3x, Digi Bend at 3.5x), and somewhat below that
  next to a Macro Osc.
- The filter's Track follows the speed from normal, so it is at its Cutoff at 0 V too.

## The text and the values (step 3, 2026-12-23; on the module, tried by the user)

The row below Speed in Voice > Source with the WORM, by its mode:
- **Text** (S&S Text, Intelli Text, Votrax Text, SAM Text, SAM Text Spd): up to 32 characters, typed
  as a preset's name is. The new text is spoken from the next trigger, or when the phrase comes
  round again. Digits are read as numbers, signs by their names. Saved empty: "worm speech worm"
  again.
- **Values** (the 21 raw and bend modes; 4 to 240 of them): a bar for each. Turn to choose one,
  press and turn to change it; it is heard at once. The last place puts them all back.
  - X and Y still set one value at a time, X which and Y what. Once values are edited they do so
    only when they are moved (or a CV moves them). What they do is not stored in the values.
  - One set of values for a voice, belonging to the mode it was edited in: another mode plays its
    own start values, and going back brings the edited ones again. Editing in another mode
    replaces them.
- Presets keep both.

## Play: Loop or Once (2026-12-23; on the module, tried by the user)

The synthesizers never stop by themselves: at the end of a phrase they begin it again. So a short
trigger with a long Release said a word more than once. The last row, **Play**:
- **Loop** (as before, and in presets from before): again and again, as long as the envelope lets it be heard.
- **Once**: one time for each trigger, then a fade of 6 ms and silence, however long the Release. In the phoneme
  modes that is one phoneme. A finished voice costs next to no time.
- Always Loop, the row dimmed: S&S Raw (8 to 10), Votrax Raw (35) and Klatt Raw (59), which have no end;
  Intelli Bend (28), whose trigger holds its values instead of starting it (as Votrax Raw's); Compost (63, 64).

A trigger starts the phrase from silence and from the synthesizer's rest: what the last sound left in its
filters is cleared (it clicked at a quick retrigger). The delay's and reverb's tails go on.

## Two WORMs (2026-12-23; on the module, tried by the user)

Both voices can be WORMs, each with its own mode, settings, text, values and Compost memory.
- From trigger to sound: 5.8 ms with one, 8.7 ms with two (12 blocks rendered ahead, not 8).
- With two, modes 12 and 13 (Speak & Spell) and 54 to 58 (Klatt) stop at 200 %; the Speed row says
  *200 % (2 WORMs)*. All others keep their own top speed.
- Measured (audio block, us of 725, average / most): both held 316 / 489; struck by LFOs about 7 times a second
  331 / 514; no late block. Not measured: such strikes at 200 % and 400 %.
- How: the synthesizers keep their state in fixed places, which the two voices exchange (`components/worm/README.md`).

## Which core it runs on

A task of its own on core 0, below the Macro Osc and WiFi, above the menus. Beside a Macro Osc a heavy mode (56, 58) at 4
times leaves the menus and the web server little time. Tried on core 1, beside
the audio task (2026-12-24, on the module): no gap in the sound, but the WORM slower (two of them at a quarter to a
half of the speed) and late, as the audio task takes more there than the Macro Osc does here. It stays on core 0. Figures:
PROGRESS.md, "Plan: the WORM's rendering on core 1", Result.

## What the tests on the module used (2026-12-23)

WORM on voice 2, Macro Osc sounding on voice 1, Speed at **400 %** throughout. (That build still had
normal speed at +2 V.)

| Pitch CV | Plays at | Same as, with Speed 100 % | Modes |
|---|---|---|---|
| 0 V (nothing set) | 1x | +2 V | all 64 |
| about +1 V (`cv:2=1430`) | 2x | about +3 V | NVP (60 to 62) |
| about +2 V (`cv:2=2012`) | 4x, or the mode's limit | about +4 V | the heavier modes |

The voltages above 0 V were readings set over USB in place of the CV input, not voltages at the jack.
The volts are worked out from the default calibration (588 counts a volt, 2012 for normal speed), so
they are approximate.
