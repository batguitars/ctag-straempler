# The WORM voice: pitch, speed and how it was tested

## Pitch CV and speed

The WORM has no notes: Pitch, Pitch CV and Playback Speed set how fast it speaks (pitch and time
together), times its own Speed setting. With V/oct at 100 % a volt is an octave, and **+2 V is normal
speed**, as for a sample.

| Pitch CV | Speed 100 % | Speed 400 % |
|---|---|---|
| 0 V (nothing patched) | 1/4x | 1x (normal) |
| +1 V | 1/2x | 2x |
| +2 V | 1x (normal) | 4x |
| +3 V | 2x | 4x |
| +4 V | 4x | 4x |

- **With nothing patched into its Pitch CV input the module reads 0 V**, so that is the default: at
  Speed 100 % the WORM speaks at a quarter of normal speed, two octaves down.
- 4x is the fastest. The heavier modes stop earlier, at what the module can work out in time (NVP,
  Digitalker and Rsynth at 2x, most Votrax modes at 3x, Digi Bend at 3.5x), and somewhat below that
  next to a Macro Osc.
- To hear normal speed without a cable: Speed 400 %.
- Possible change, not decided: 0 V as normal speed for the WORM only. It would then no longer track
  the same CV as the samples and the Macro Osc.

## What the tests on the module used (2026-12-23)

WORM on voice 2, Macro Osc sounding on voice 1, Speed at **400 %** throughout.

| Pitch CV | Plays at | Same as, with Speed 100 % | Modes |
|---|---|---|---|
| 0 V (nothing set) | 1x | +2 V | all 64 |
| about +1 V (`cv:2=1430`) | 2x | about +3 V | NVP (60 to 62) |
| about +2 V (`cv:2=2012`) | 4x, or the mode's limit | about +4 V | the heavier modes |

The voltages above 0 V were readings set over USB in place of the CV input, not voltages at the jack.
The volts are worked out from the default calibration (588 counts a volt, 2012 for normal speed), so
they are approximate.
