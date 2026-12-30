# Strämpler: the manual

For firmware 0.4.3 (Forestcaver). The [readme](readme.md) has the hardware, how to flash and how to build.

**Contents**

1. [The module](#1-the-module)
2. [Getting around](#2-getting-around)
3. [First steps](#3-first-steps)
4. [Workflows](#4-workflows)
5. [Play: every option](#5-play-every-option)
6. [Get: sounds from Freesound and the web page](#6-get-sounds-from-freesound-and-the-web-page)
7. [Rec: recording and slicing](#7-rec-recording-and-slicing)
8. [Tape](#8-tape)
9. [Preset](#9-preset)
10. [More: settings, calibration, about](#10-more-settings-calibration-about)
11. [If something does not work](#11-if-something-does-not-work)
12. [Lists](#12-lists)

---

## 1. The module

Strämpler has **two voices**. Each plays one of four sources:

| Source | What it is |
|---|---|
| **Sample** | a sound from the SD card, as long as you like |
| **Macro Osc** | an oscillator with 24 models: analogue, FM, chords, strings, drums |
| **WORM** | 64 modes of old speech synthesizers |
| **Link** | sound from Ableton Live, over WiFi |

| Control or jack | What it does |
|---|---|
| **DATA** | the encoder: turn, press, hold. Everything on the screen is done with it |
| **TR 1**, **TR 2** (buttons and jacks) | play voice 1 and voice 2 |
| **CV 1**, **CV 2** | the pitch of voice 1 and voice 2 |
| **CV 3** to **CV 8** | anything you choose in the CV Matrix; CV 5 to 8 have a knob as well |
| **IN L**, **IN R**, **GAIN** | the stereo input and its level |
| **OUT L**, **OUT R** | the stereo output |

**How the sound goes through the module:**

```
Voice:   Source > Envelope, Volume > Distortion > Filter > Compressor > Pan
Input:   Volume, Pan
Tape:    Level, Pan

Each of them goes to the mix, and through its sends to the effects:

   voices, input, tape ----------------------------> mix > Compressor > OUT
            |                                         ^
            +-- sends > Delay, Reverb, Chorus --------+
```

---

## 2. Getting around

### The encoder

- **Turn** to move, or to change a selected value. Turn slowly for single steps, fast for big ones.
- **Press** to open a page or to select a value. Press again to let go of it.
- **Hold** (0.4 s) to go back one step.

A row in grey has no effect at the moment, because of another setting: *Threshold* while the recording starts by a press, for example.

### The main screen

![The main screen](docs/manual/main.png)

It shows each voice's sound with its playhead, how it plays, and the preset. Turn to choose a menu, and press to open it:

| Menu | For |
|---|---|
| **Play** | the voices, effects, tempo, LFOs, envelopes and the CV Matrix |
| **Get** | sounds from Freesound, and the web page's address |
| **Rec** | recording, and editing and slicing sounds |
| **Tape** | the four-track tape |
| **Preset** | saving and loading everything on the Play pages |
| **More** | settings, CV calibration, information |

The bars beside the clock are the WiFi signal. A `*` after the preset's name means that something has changed since it was saved.

**CLIP** in red in the clock's place: the output is too loud and distorts. Turn down a Volume, a send or a track.

### The Live page

![The Live page](docs/manual/live.png)

**Hold** the encoder on the main screen. This page is made for playing on stage: Volume, Cutoff, Delay and Reverb send of both voices, the preset, and the output level.

- Turn to a value, press, turn to change it, press again.
- Press on the preset's line and turn to choose another one. Nothing changes until you press.
- **Out** is yellow from -12 dB on, and red just below the limit.

Hold again to go back.

### Typing text

![The keyboard](docs/manual/keyboard.png)

Turn to a character and press. **abc**, **ABC**, **123** and **#+=** change the characters. **Save** is one click back from the first character. Hold to cancel.

---

## 3. First steps

1. **Connect** OUT L and OUT R to your mixer. Put in the SD card and switch on.
2. **Choose a sound.** Play > Voice 1 > Source > **Sound** > Freesound or My sounds. Turn to a sound and press.
3. **Play it.** Press TR 1. The sound lasts as long as you hold the button. If it should play on by itself, set Voice 1 > **Trigger** to *On/off*.
4. **Loop it.** On the same Source page set **Mode** to *Loop*. Move **Loop Start** and **Loop End** and watch the red lines in the picture.
5. **Shape it.** Voice 1 > **Filter**: turn it on and move the Cutoff.
6. **Give it space.** Play > Effects > **Reverb**: turn it on and turn up **V1 Send**.
7. **Save it.** Preset > Presets > **New**, type a name, and Save.

No sounds on the card yet? Set up the WiFi (More > Settings > **WiFi name**), then open the web page, whose address is under More > About, and upload some. Or set Voice 1 > Source to *Macro Osc*: that needs no sound at all.

---

## 4. Workflows

### Play a sound in tune from a keyboard

1. Connect the keyboard's pitch CV to CV 1 and its gate to TR 1.
2. Play > Voice 1 > **Pitch CV**: *V/oct* for glides, *Semitones* for exact notes.
3. A sample plays at its own pitch at **+2 V** (often C2). Use **Pitch** to transpose.
4. If notes are out of tune, calibrate the inputs once: More > **Calibrate CV** ([how](#calibrate-cv)).

### Sample something and slice it

1. Rec > **Source**: *Input*. Set the level with GAIN: the meters are at the bottom of the page.
2. **Then**: *Voice 1*, so that voice 1 plays the recording at once.
3. Press **Record**, play, press again.
4. **Edit**, press on the new recording, press again for the actions, and choose *Auto slices: few*, *more* or *many*.
5. Play > Voice 1 > Source > **Mode**: *Slice*. Each trigger now plays the next slice.
6. To pick the slices by CV: CV Matrix > a CV > Destination > Voice 1 > **V1 Slice**.

### Play a sound backwards

1. Play > Voice 1 > Source: *Sample*, and choose the **Sound**.
2. On the Voice 1 page, turn **Speed** to **-100 %**: the normal speed, backwards. At -50 % it is half as fast and an octave lower.
3. Trigger the voice. It starts at the end of the sound. For a sound that goes on, set **Mode** to *Loop*.

A CV on **V1 Speed** in the CV Matrix can turn it round too: below its middle the sound plays backwards.

To have it on the tape: **Tape** > Set > **Source** *Voice 1*, choose the track in **Trk**, press **Rec** and trigger the voice. With Set > **Start** *Rec: on a trigger* the recording begins exactly with the note.

### Turn the Macro Osc or an effect chain into a sample

- **A single note:** Rec > Source *Voice 1*, Start *Play*, and Max length as long as the note should be. Press Record: the module plays the note itself and records it from its first sample.
- **All that you hear:** Rec > Source *Output*.
- **The bare oscillator:** Source *Voice 1 raw*.

### Make a drum kit from single sounds

- **On the module:** Rec > Edit > **+ Make a kit**, and choose 2 to 16 sounds.
- **On the web page:** upload several files at once.

Either way you get one sound with a slice for each. Play it in *Slice* mode.

### Make a rhythm without a sequencer

1. Play > **Tempo**: set the BPM, or tap it.
2. Play > LFOs > LFO 1: Shape *Square*, Speed by *Clock*, Speed *x4* (sixteenths).
3. CV Matrix > LFO 1 > Destination > Voice 1 > **V1 Trigger**, Amount 100 %.
4. **Probability** at 70 % leaves out some of the notes. **Width** makes them shorter or longer.

### Let the kick push everything down

1. Put the kick on voice 1.
2. Play > Effects > **Compressor**: on. **Duck** 50 %, **Duck by** *V1's trigger*.

Everything but the kick now makes room for it. With *Duck by: The beat* it pumps in time without a kick.

To push down only one voice: give it a second envelope. CV Matrix > Envelope 3 > Destination > **V2 Volume**, Amount *-60 %*, and set Envelope 3's Trigger to *Voice 1*.

### Build a song on the tape

1. **Tape** > press Play > **New tape**.
2. Set the tempo in Play > Tempo. In **Set**: Source *Voice 1*, Start *On the beat*, Count-in *1 bar* if you like.
3. **Loop** > *set start and end*, 4 or 8 bars.
4. Press **Rec** and play. Press Rec again to stop recording: the tape goes on.
5. **Trk** > Track 2, change the sound, and record the next part. With **Set > Record** on *Add* you record on top of what is there.
6. For the chorus: **Edit** > *Copy* > the loop, all tracks. Then **Loop** > *next part*, and **Edit** > *Drop*. Change what should be different.
7. Balance the tracks in **Set > Mixer**, with sends to the effects.
8. **Set > Mix down** makes a stereo sound of it, in My sounds.

**Undo** takes back the last eight takes and edits, so try things out.

### Cut a sample out of the tape

1. **Tape** > **Loop** > *set start and end*, around the part you want. *start at the sound* takes away the silence before it, *trim by 10 ms* is for the fine work, and *in here* and *out here* set the ends by ear while the tape plays.
2. Mix down takes all tracks you can hear. For one track alone, mute the others in **Trk** or in Set > Mixer.
3. **Set** > **Mix down to**: *Voice 1* or *Voice 2*. That voice's Source page must be on *Sample*.
4. **Set** > **Mix down**. The new sound, `TAPE_0001` and so on, is in that voice at the next trigger, and in My sounds.

The sound is in stereo, with the mixer's levels and pans, without the delay, reverb and chorus. The tape stays as it is.

**Several samples from one part:** mix the whole part down, open it in Rec > **Edit**, and choose *Grid: 4, 8, 16 slices* or *Auto slices*. With the voice's **Mode** on *Slice*, each trigger plays one. For a piece as a sound of its own: *Set the start here*, *Set the end here*, *Trim to a new file*.

**Turn a part of the tape round:** mix it down to a voice, set that voice's **Speed** to -100 %, and record it onto a track again, with Set > **Source** on that voice.

### Play together with Ableton Live

**The same tempo:** Play > Tempo > **Link** > *On*. In Live, switch on Link. A tempo change on either side is everybody's.

**Live's sound through the module:**

1. In Live's Link settings, turn on Link Audio (Live 12.4 or later).
2. Play > Voice 1 > Source: *Link*.
3. **Sound from**: a track, a return, or Main.
4. **Delay**: *1 bar*. Live is then heard exactly one bar late, so that it is in time with the module.
5. Trigger voice 1. Live now goes through voice 1's envelope, filter, distortion and sends.

Good WiFi matters here. If the sound drops out, connect Live's computer to the router by cable.

### Play live

1. Save a preset for each song or part (Preset > Presets > New).
2. Hold the encoder on the main screen for the **Live page**, and change presets there.
3. Set up the performance controls in the CV Matrix: the knobs of CV 5 to 8 on filter cutoff, sends, or the WORM's controls.
4. For the tape: Set > **Buttons** *Tape*: TR 1 then starts and stops it, and TR 2 records for as long as you hold it.

---
## 5. Play: every option

"At first" is the value in a new preset, and after Preset > Presets > Reset.

### Voice 1 and Voice 2

![The Voice page](docs/manual/voice.png)

| Option | Values | At first | What it does |
|---|---|---|---|
| **Volume** | 0 to 200 % | 100 % | the voice's level. The envelope opens the sound up to it |
| **Pan** | left to right | C | the place between left and right |
| **Pitch** | -12 to +12 st | 0 | transposes in semitones, on top of the pitch CV |
| **Pitch CV** | Off, Semitones, V/oct | Off | how CV 1 (CV 2 for voice 2) sets the pitch |
| **Speed** | -100 to +100 % | +100 % | the playback speed. Below 0 the sound plays backwards |
| **Delay Send** | 0 to 100 % | 0 % | how much goes to the delay |
| **Reverb Send** | 0 to 100 % | 0 % | how much goes to the reverb |
| **Chorus Send** | 0 to 100 % | 0 % | how much goes to the chorus |
| **Trigger** | Hold, On/off | Hold | *Hold*: plays while the trigger is high. *On/off*: one trigger starts it, the next stops it |
| **Source** | | Sample | opens the page of what the voice plays |
| **Filter**, **Envelope**, **Distortion** | | | open their pages |

A send does nothing until its effect is on. The row says so: *40 % (Delay off)*.

### Source: Sample

![A sample's Source page](docs/manual/source.png)

| Option | Values | At first | What it does |
|---|---|---|---|
| **Source** | Sample, Macro Osc, WORM, Link | Sample | what the voice plays |
| **Sound** | Freesound, My sounds | | chooses the sound. It plays from the next trigger on, or at once in a voice that is sounding |
| **Mode** | Single Shot, Loop, Ping Pong, Slice | Single Shot | *Single Shot*: once to the end. *Loop*: round and round. *Ping Pong*: to and fro. *Slice*: one slice per trigger |
| **Start** | 0 to 100 % | 0 % | where a trigger begins (green line) |
| **Loop Start** | 0 to 100 % | 0 % | where the loop begins (red) |
| **Loop End** | 0 to 100 % | 100 % | where the loop ends (red) |
| **Loop Position** | 0 to 100 % | 0 % | moves the whole loop through the sound |

In *Slice* mode the picture shows the slices, with the last one played lit up. Slices are made in Rec > Edit.

### Source: Macro Osc

![The Macro Osc](docs/manual/macro.png)

| Option | Values | At first | What it does |
|---|---|---|---|
| **Model** | 24 models ([list](#macro-osc-models)) | Virtual Analog | the kind of oscillator |
| **Harmonics**, **Timbre**, **Morph** | 0 to 100 % | 50 % | the model's three main controls. What they do differs from model to model: turn them and listen |
| **Decay** | 0 to 100 % | 50 % | how long the note's own fading takes |
| **Gate Colour** | 0 to 100 % | 50 % | how the low-pass gate closes: only quieter, or darker as well |
| **Low-pass Gate** | Off, On | On | *On*: each trigger plucks the sound. *Off*: it sounds on, and only the voice's envelope shapes it |
| **Aux** | Off, Right | Off | *Right*: the model's second output on the right channel. Takes more of the processor |

### Source: WORM

![The WORM](docs/manual/worm.png)

| Option | Values | At first | What it does |
|---|---|---|---|
| **Mode** | 64 modes ([list](#worm-modes)) | Speak&Spell | the synthesizer and what it says |
| **X**, **Y**, **Z** | 0 to 100 % | 50 % | depend on the mode. The page says what they are: *X Pitch*, *Y Bank*, *Z Phrase* |
| **Speed** | 13 to 400 % | 100 % | pitch and time together. Heavy modes stop earlier, at what the module can do in time |
| **Text** | 32 characters | | in the Text modes: what it speaks. The next trigger starts it |
| **Values** | | | in the Raw and Bend modes: all of the synthesizer's inner values as bars, to change one by one |
| **Play** | Loop, Once | Loop | *Loop*: again and again. *Once*: one time for each trigger |

The WORM speaks at its normal speed at **0 V** pitch CV, not at +2 V as a sample does. More about it is in [WORM.md](WORM.md).

### Source: Link

![Link as a source](docs/manual/link.png)

*(From the simulator, whose sender is called "Tone / Sine". Yours is called "Live / Main", for example.)*

| Option | Values | At first | What it does |
|---|---|---|---|
| **Sound from** | the channels Live offers | | a track, a return or Main. One choice for both voices |
| **Delay** | 1 beat, 2 beats, 1 bar | 1 beat | that much late, in time with the module's beats. A bar is 4 beats |
| | 100, 150, 200, 250, 300, 400, 500 ms | | as soon as the WiFi allows, not on the beat. Choose more if there are gaps |

The line below says whether sound comes, how late it is, and how many gaps there were. Pitch and Speed do nothing to Live's sound. A bar fits from about 40 BPM up; if the memory is short, half is taken and the page says so.

### Filter

![The filter](docs/manual/filter.png)

| Option | Values | At first | What it does |
|---|---|---|---|
| **Filter** | Off, On | Off | |
| **Type** | Low-pass, High-pass, Band-pass, Notch, Morph | Low-pass | *Morph* goes smoothly from low-pass through band-pass to high-pass |
| **Cutoff** | 20 Hz to 18 kHz | 1 kHz | |
| **Resonance** | 0 to 100 % | 0 % | at 100 % the filter sings by itself |
| **Slope** | 12, 24 dB/oct | 12 | with Low-pass and High-pass: how steep |
| **Width** | 0.1 to 8 octaves | 1 | with Band-pass and Notch, in Slope's place |
| **Morph** | 0 to 100 % | 0 % | with Morph, in Slope's place: 0 low-pass, 50 band-pass, 100 high-pass |
| **Track** | 0 to 100 % | 0 % | the cutoff follows the voice's pitch |

The yellow dot shows where the cutoff is right now, with every CV, LFO and envelope that moves it.

### Distortion

![The distortion](docs/manual/distortion.png)

| Option | Values | At first | What it does |
|---|---|---|---|
| **Type** | Off, Soft, Warm, Fold, Crush | Off | *Soft*: gentle saturation. *Warm*: asymmetrical, like a tube. *Fold*: a wavefolder. *Crush*: fewer bits and samples |
| **Drive** | 1 to 100 | 1 | how hard. With Crush it is the sample rate, in kHz |
| **Mix** | 0 to 100 % | 100 % | from the clean to the distorted sound |
| **Keep Level** | Off, On | Off | *On*: Drive changes the tone, not the loudness |
| **Bits** | with Drive, 1 to 16 | with Drive | Crush only |
| **Snap** | Off, On | Off | Crush only. *On*: hard, as old samplers were. *Off*: smoother |

### Effects

Play > Effects has five pages. The delay, reverb and chorus are **send effects**: each voice, the input and each tape track sends as much as you like to them.

**Delay**

![The delay](docs/manual/delay.png)

| Option | Values | At first | What it does |
|---|---|---|---|
| **Delay** | Off, On | Off | |
| **Mode** | Stereo, Ping Pong | Stereo | *Ping Pong*: the echoes go from side to side |
| **Time** | up to 1500 ms | 250 ms | used when Note is Off. Turned while echoes sound, it goes to the new time as a tape does: the echoes rise in pitch on the way to a shorter time and fall on the way to a longer one, by an octave at the most. A CV on Delay Time and a change of tempo do the same |
| **Note** | Off, 1/32 to 1/2 ([list](#note-values)) | Off | the time in note values of the tempo. A note that would last longer than 1.5 s is halved until it fits |
| **Pan** | left to right | C | |
| **Feedback** | 0 to 100 % | 32 % | how many echoes. At 100 % they do not end |
| **Level** | 0 to 200 % | 50 % | how loud the echoes are |
| **V1 Send**, **V2 Send**, **In Send** | 0 to 100 % | 0 % | the same values as on the Voice and External In pages |

**External In:** the stereo input, mixed with the voices.

| Option | Values | At first |
|---|---|---|
| **External In** | Off, On | Off |
| **Volume** | 0 to 200 % | 100 % |
| **Pan** | left to right | C |
| **Delay Send**, **Reverb Send**, **Chorus Send** | 0 to 100 % | 0 % |

**Reverb**

| Option | Values | At first | What it does |
|---|---|---|---|
| **Reverb** | Off, On | Off | |
| **Level** | 0 to 100 % | 50 % | |
| **Time** | 0 to 100 % | 50 % | how long it lasts |
| **Damping** | 0 to 100 % | 30 % | how dark it is |
| **Diffusion** | 0 to 100 % | 70 % | how dense: low values sound like single echoes |
| **V1 Send**, **V2 Send**, **In Send** | 0 to 100 % | 0 % | |

**Compressor**

![The compressor](docs/manual/compressor.png)

| Option | Values | At first | What it does |
|---|---|---|---|
| **Compressor** | Off, On | Off | the one on the whole mix, just before the output |
| **Amount** | 0 to 100 % | 40 % | brings loud and quiet closer, and makes the whole louder again |
| **Mix** | 0 to 100 % | 100 % | from the untouched to the compressed sound |
| **Duck** | 0 to 100 % | 0 % | pushes everything down, and lets it come back within the beat |
| **Duck by** | V1's trigger, The beat, V2's trigger | V1's trigger | what sets it off. That voice itself is not pushed down |
| **V1 Amount**, **V2 Amount** | 0 to 100 % | 0 % | a compressor for that voice alone. Works with the main one off, too |
| **V1 Mix**, **V2 Mix** | 0 to 100 % | 100 % | |
| **Reduction** | | | shows how much the main one holds back |

**Chorus**

| Option | Values | At first | What it does |
|---|---|---|---|
| **Chorus** | Off, On | Off | |
| **Rate** | 0.05 to 6 Hz | 0.78 Hz | how fast it moves |
| **Depth** | 0 to 100 % | 40 % | how far |
| **Width** | 0 to 100 % | 100 % | 0: mono. 100: left and right swing against each other |
| **V1 Send**, **V2 Send**, **In Send** | 0 to 100 % | 0 % | |

### Tempo

![Tempo](docs/manual/tempo.png)

| Option | Values | At first | What it does |
|---|---|---|---|
| **BPM** | 20 to 300 | 120 | the tempo for the delay's notes, LFOs, the ducking and the tape |
| **Tap** | | | press in time |
| **Clock** | | | shows the clock's input. Choose it in the CV Matrix: a CV > Destination > Tempo > **Tempo Clock** |
| **Pulses a Beat** | 1, 2, 4, 24 | 4 | how many clock pulses a quarter note has |
| **Link** | Off, On | Off | shares the tempo with Ableton Live, Move, Push and other apps with Link |

If several are there, the clock at a CV input goes before Link, and Link before the BPM.

### LFOs

![An LFO](docs/manual/lfo.png)

There are eight. What each one moves is set in the CV Matrix; **Moves** shows it here.

| Option | Values | At first | What it does |
|---|---|---|---|
| **Shape** | Sine, Triangle, Saw up, Saw down, Square, Random | Sine | |
| **Width** | 1 to 99 % | 50 % | Square only: how much of the cycle is high |
| **Range** | Bipolar, Unipolar | Bipolar | *Bipolar*: up and down from the setting. *Unipolar*: only up |
| **Speed by** | Hz, Clock | Hz | |
| **Speed** | 0.01 to 30 Hz | 1 Hz | by the Clock: x8, x4, x3, x2, x1, /2, /3, /4, /8, /16, /32 or /64 of a beat |
| **Phase** | 0 to 355 deg | 0 | where in its cycle it is, to set two LFOs apart |
| **Probability** | 0 to 100 % | 100 % | the chance that a cycle comes at all |
| **Restart** | Off, Trigger 1, Trigger 2 | Off | a trigger begins the cycle again |
| **Level** | 0 to 100 % | 100 % | how far it goes, on everything it moves |

### Envelopes

![An envelope](docs/manual/envelope.png)

There are four, and they belong to no voice. At first Envelope 1 shapes voice 1's Volume and Envelope 2 voice 2's.

| Option | Values | At first | What it does |
|---|---|---|---|
| **Attack** | 1 ms to 10 s | 2 ms | how fast it opens |
| **Decay** | 1 ms to 10 s | 505 ms | how fast it falls to Sustain |
| **Sustain** | 0 to 100 % | 100 % | where it stays while the trigger is held |
| **Release** | 1 ms to 10 s | 2 s | how fast it closes after that |
| **Trigger** | Voice 1, Voice 2, Either voice, CV Matrix only | Voice 1 (Envelopes 1 and 3), Voice 2 (2 and 4) | what starts it |

**A voice without an envelope** on its Volume sounds on by itself if it plays a loop, the Macro Osc or the WORM: good for drones, or for an LFO to shape. Take the envelope away in the CV Matrix (Destination *None*). To make such a voice wait for a trigger, set More > Settings > **Voice Start** to *On trigger*.

### CV Matrix

![The CV Matrix](docs/manual/matrix.png)

It connects CV 1 to 8, the eight LFOs and the four envelopes to the parameters. The bars show each source live, which also helps to find the right cable.

1. Press on a source's row.
2. Turn to **Amount** or **Destination** and press.
3. **Amount** goes from -100 to +100 %. Below 0 it works the other way round.
4. **Destination** opens a list of groups, then of parameters ([all of them](#cv-matrix-destinations)). Hold to go back without a change.

![Choosing a destination](docs/manual/destination2.png)

- *(also LFO 1)* behind a destination: something else moves it already. That is fine, they add up.
- **+ Another destination**, at the end of the groups: the same source moves one more thing, with an amount of its own. There are 16 of these.
- **None** takes the connection away.
- CV 1 and CV 2 are the voices' pitch, set on the Voice page.

---

## 6. Get: sounds from Freesound and the web page

| Option | What it does |
|---|---|
| **Tag** | searches [freesound.org](https://freesound.org) by a tag |
| **ID** | downloads the sound with that number |
| **Text** | searches by words |
| **Upload** | shows the address of the module's web page |

Turn through the results and press to download one. It is then under Play > Voice > Source > Sound > **Freesound**. Searching needs the WiFi and an API key of your own, free from [freesound.org/apiv2/apply](https://freesound.org/apiv2/apply). Please keep to each sound's licence, which the module shows with it.

**The web page** opens in any browser on the same WiFi. More > About shows its address, with a QR code on the third page. There you can:

- **upload** sounds in any format the browser plays (WAV, MP3, FLAC, OGG and others). Several files at once become a kit, with a slice for each;
- **listen** to, rename, delete and download your sounds, and give them to a voice;
- **search Freesound**;
- set the **Freesound API key** and the **boot logo**.

A sound that a voice has at the moment cannot be deleted.

---

## 7. Rec: recording and slicing

![The Rec page](docs/manual/rec.png)

| Option | Values | At first | What it does |
|---|---|---|---|
| **Record** | | | press to start (or to arm), press again to stop. It goes on when you leave the page |
| **Source** | Input, Output, Voice 1, Voice 2, Voice 1 raw, Voice 2 raw | Input | *Output*: all that you hear. *Voice*: that voice alone, without the delay and reverb. *raw*: before its envelope, distortion and filter |
| **Start** | Press, Gate 1, Gate 2, Threshold, Play | Press | *Gate*: records while the trigger is high. *Threshold*: when it gets loud enough. *Play*: plays the voice itself and records the note |
| **Threshold** | -60 to -6 dB | -30 dB | for Start *Threshold* |
| **Format** | Stereo, Mono | Stereo | |
| **Max length** | 5, 10, 20, 30, 60, 120, 180, 300 s | 60 s | the recording stops there. With Start *Play* it is the note's length |
| **Then** | Nothing, Voice 1, Voice 2 | Nothing | that voice plays the recording at once |
| **Monitor** | Off, On | Off | hear the input while this page is open |
| **Edit** | | | opens the editor |

Recordings are called `REC_0001`, `REC_0002` and so on. Nothing is overwritten. You find them under *My sounds*.

### Edit

![The editor](docs/manual/edit.png)

The list has your sounds, and two more entries: **+ Copy a sound** (to edit a copy, a Freesound sound for example) and **+ Make a kit** (joins 2 to 16 sounds).

In the picture, turn to move the cursor and press for the actions:

| Action | What it does |
|---|---|
| **Turning: cursor > zoom** | turning now zooms in and out. Choose it again to go back |
| **Play the slice** | the one under the cursor |
| **Add a slice here**, **Delete the nearest slice**, **Clear the slices** | up to 32 slice markers |
| **Set the start here**, **Set the end here**, **Reset start and end** | what is played of the sound |
| **Grid: 4, 8, 16 slices** | equal parts |
| **Auto slices: few, more, many** | at the sound's attacks |
| **Trim to a new file** | start to end as a new sound. The old one stays |
| **Rename the file**, **Delete the file** | |

---
## 8. Tape

![The tape](docs/manual/tape.png)

A four-track recorder on the SD card. It plays beside both voices. A tape is 6 minutes long and holds up to 30 minutes of recordings.

The page shows, from top to bottom: the actions; the tape's name, place (time, and bar.beat) and tempo; the chosen track, what it records, and the loop; the loop in green; the tracks; and a line of news. The bar at the bottom is the level of what Rec records: set it before you start.

| Action | What it does |
|---|---|
| **Play** | starts and stops. Without a tape it opens the list: choose *New tape* |
| **Rec** | records onto the chosen track, and starts the tape if it stands. Press again to stop recording: the tape plays on |
| **<<** | back to the start of the loop, or of the tape |
| **Go** | press, turn to move along, press |
| **Trk** | **Track 1 to 4**: the one to record on. **Mute 1 to 4**. **Level 1 to 4** |
| **Loop** | see below |
| **Edit** | see below |
| **Undo** | takes back the last take or edit, up to eight of them |
| **Set** | the settings, further below |

### Loop

| Entry | What it does |
|---|---|
| **on**, **off** | |
| **set start and end** | turn to move the start, press, turn to move the end, press |
| **trim by 10 ms** | the same in small steps |
| **start at the sound** | moves the loop to where its first sound begins |
| **in here**, **out here** | sets the start or the end at the tape's place, by ear while it plays |
| **next part**, **previous part** | moves the loop by its own length, from verse to chorus. While the tape plays it waits for the loop's end, so it stays in time |

While it records in a loop, each pass hears the one before, and each pass is one step of Undo.

### Edit

| Entry | What it does |
|---|---|
| **Lift** | takes a part away and keeps it |
| **Copy** | keeps it and leaves it there |
| **Drop** | puts down what you lifted or copied last, at the tape's place, as often as you like |
| **Split** | cuts the take in two at the tape's place |
| **Redo** | takes an Undo back |

Lift and Copy ask what: *the take here*, *the loop* on the chosen track, or *the loop, all tracks*. Edits never change a recording itself.

### Set

![The tape's settings](docs/manual/tape_set.png)

| Option | Values | At first | What it does |
|---|---|---|---|
| **Source** | Voice 1, Voice 2, Input, Mix | Mix | what Rec records. *Mix*: all that you hear except the tape |
| **Record** | Replace, Add | Replace | *Add*: records on top of what is there |
| **Mixer** | | | opens the mixer |
| **Buttons** | Voices, Tape | Voices | *Tape*: TR 1 starts and stops the tape, TR 2 records while it is held |
| **Start** | At once, On the beat, Rec: on a trigger | At once | *Rec: on a trigger*: the recording begins with the next note |
| **Count-in** | Off, 1 or 2 bars | Off | clicks before Rec, when the tape stands. They are not recorded |
| **Loop fade** | Off, 10, 25, 50, 100 ms | Off | blends the loop's end into its start, for pads |
| **Grid** | 1 bar, 1 beat, 1/2 beat, 1/4 beat | 1 beat | the steps of Go, of the loop, and of Drop while the tape plays |
| **Mix down** | | | makes a stereo sound of the loop, or of the whole tape if there is no loop. Without what comes back from the effects |
| **Mix down to** | Nothing, a voice, a track | Nothing | *Nothing*: only the new sound in My sounds, called `TAPE_0001` and so on. A voice then plays it at once. *A track*: puts all tracks together on that one, in mono unless it is a stereo track, to free the others |
| **Tracks** | 4 mono, 1+2 stereo, 3+4 stereo, Both stereo | 4 mono | makes two tracks one stereo track |
| **Tapes** | | | open, new, copy, rename, close, delete |

### Mixer

![The tape's mixer](docs/manual/mixer.png)

For the track, or stereo pair, in the first row: **Level** (turn below 0 to mute it), **Pan**, **Delay Send**, **Reverb Send** and **Chorus Send**. All sends are 0 at first. They are saved with the tape, not with the preset.

### The tape by CV

The CV Matrix has a group **Tape**: *Tape Play* (each trigger starts or stops), *Tape Rec* (records while high), *Tape Next* and *Tape Previous* (the loop's next or previous part), and the four track levels. A sequencer can switch from verse to chorus that way.

---

## 9. Preset

![The presets](docs/manual/presets.png)

A preset holds everything on the Play pages, and which sounds the voices have. The sounds, the tapes and the settings under More are not in it.

**Presets**

| Action | What it does |
|---|---|
| **Load** | choose one and press. If something has not been saved, the module asks first |
| **Save** | saves over the current one |
| **New** | saves as a new one: a name of up to 12 letters and digits |
| **Delete** | not the one in use |
| **Reset** | all Play pages back to their starting values |

**Banks** are sets of up to 30 presets each: **Load**, **New** (a name of up to 8 characters), **Delete**.

---

## 10. More: settings, calibration, about

### Settings

![The settings](docs/manual/settings.png)

The settings are saved, and the WiFi connects anew, when you **leave** this page.

| Option | Values | At first | What it does |
|---|---|---|---|
| **WiFi name** | the networks in reach | | 2.4 GHz only |
| **WiFi password** | | | |
| **API Key** | | | for searching Freesound. Easier to paste on the web page |
| **Timezone** | | | for the clock |
| **Screensaver** | Off, 1, 2, 5, 10, 15, 30, 60 min | 10 min | |
| **Long Press** | 0.25, 0.3, 0.4, 0.5, 0.6, 0.8, 1 s | 0.4 s | how long holding the encoder takes |
| **Preview** | Off, On | Off | plays a sound's first seconds while you browse the lists |
| **Swap CV 6/7** | Off, On | Off | for the Antumbra version, where the two are the wrong way round |
| **Voice Start** | By itself, On trigger | By itself | for voices without an envelope: whether they sound from the start |

### Calibrate CV

You need a keyboard or MIDI-to-CV that puts out **1 V at C1 and 3 V at C3**. You do this only once.

1. More > Calibrate CV > **Start**.
2. Unplug CV 1 to 4 and press **Measure**.
3. Connect the pitch CV to CV 1. Hold C1 and press **Measure**. Hold C3 and press **Measure**.
4. Do the same for CV 2, or choose **Skip CV 2**.
5. **Save**.

**Reset to the defaults** removes the calibration.

### About

Three pages; turn to change them: the module and its firmware, the system, and a QR code that opens the web page on your phone.

---

## 11. If something does not work

| What you notice | What to do |
|---|---|
| **A voice is silent** | Is its **Volume** above 0? Does its trigger come? If the filter is on: is the **Cutoff** too low? Does the page show a sound under *Source*? |
| **It stops as soon as I let go** | Voice > Trigger is on *Hold*. Set *On/off*, or a longer Release |
| **It never stops** | It has no envelope on its Volume, or Trigger is on *On/off*. See [Envelopes](#envelopes) |
| **A send does nothing** | The effect is off: Play > Effects |
| **CLIP** | Too loud: turn down a Volume, a send, or a track's Level |
| **TR 1 and TR 2 do not play the voices** | Tape > Set > Buttons is on *Tape* |
| **The tempo cannot be changed** | A clock or Link sets it: Play > Tempo |
| **Notes are out of tune** | Calibrate the CV inputs. At 0 V a sample sounds two octaves down: that is normal, +2 V is its own pitch |
| **Live's sound drops out** | Choose a longer Delay on the Link page, and connect Live's computer to the router by cable |
| **Link says there is no memory** | Close the tape (Set > Tapes), or choose a shorter Delay |
| **The sound stutters with everything on** | The processor is full. Turn the reverb off, use *Soft* instead of *Warm*, or a lighter WORM mode |
| **About says "Card: 2.0 GB, set up as 4.0 GB!"** | The card is smaller than its file system says, as after copying a larger card's image onto it. Saving fails when the real room is used up. Copy its files to a computer, format the card (FAT32), copy them back |
| **The tape says the card was too slow** | Use a faster SD card. What was recorded until then is kept |
| **Something went wrong with a take** | Tape > **Undo** |

---

## 12. Lists

### Note values

1/32, 1/16 triplet, 1/16, 1/8 triplet, 1/16 dotted, 1/8, 1/4 triplet, 1/8 dotted, 1/4, 1/4 dotted, 1/2.

### Macro Osc models

VA VCF, Phase Dist, 6-Op FM 1, 6-Op FM 2, 6-Op FM 3, Wave Terrain, String Machine, Chiptune, Virtual Analog, Waveshaping, 2-Op FM, Granular, Additive, Wavetable, Chords, Speech, Swarm, Noise, Particles, String, Modal, Bass Drum, Snare Drum, Hi-Hat.

### WORM modes

What X, Y and Z do in each mode. *Number* chooses one of the synthesizer's inner values, and *Value* or *Bend* changes it.

| | Mode | X | Y | Z |
|---|---|---|---|---|
| 0 | Speak&Spell | Pitch | Bank | Phrase |
| 1 | S&S Low Bit | Pitch | Bank | Phrase |
| 2 | S&S Sing | Pitch | Bank | Phrase |
| 3 | S&S Length | Length | Bank | Phrase |
| 4 | S&S Phoneme | Pitch | Length | Phoneme |
| 5 | S&S Phon Sing | Pitch | Length | Phoneme |
| 6 | S&S Text | Pitch | - | - |
| 7 | S&S Raw 5100 | Number | Value | Pitch |
| 8 | S&S Raw 5200 | Number | Value | Pitch |
| 9 | S&S Raw 5220 | Number | Value | Pitch |
| 10 | S&S Bend 5100 | Number | Bend | Phrase |
| 11 | S&S Bend 5200 | Number | Bend | Phoneme |
| 12 | S&S Bend Words | Number | Bend | Phoneme |
| 13 | S&S Pitch 5100 | Number | Bend | Phrase |
| 14 | S&S Pitch 5200 | Number | Bend | Phoneme |
| 15 | S&S Pitch Wrds | Number | Bend | Phoneme |
| 16 | S&S Coef 5100 | Number | Bend | Phrase |
| 17 | S&S Coef 5200 | Number | Bend | Phoneme |
| 18 | S&S C+P 5100 | Number | Bend | Phrase |
| 19 | S&S C+P 5200 | Number | Bend | Phoneme |
| 20 | S&S C+P Words | Number | Bend | Phoneme |
| 21 | Intelli Phon | Pitch | Length | Phoneme |
| 22 | Intelli Sing | Pitch | Length | Phoneme |
| 23 | Intelli Text | Pitch | - | - |
| 24 | Intelli Bank 1 | Pitch | Length | Phrase |
| 25 | Intelli Bank 2 | Pitch | Length | Phrase |
| 26 | Intelli Words | Pitch | Length | Phrase |
| 27 | Intelli Bend | Number | Bend | Phrase |
| 28 | Votrax Phon | Pitch | Length | Phoneme |
| 29 | Votrax Text | Pitch | - | - |
| 30 | Votrax Gorf | Pitch | Length | Phrase |
| 31 | Votrax Wow | Pitch | Length | Phrase |
| 32 | Votrax Filter | Pitch | Bend | Phrase |
| 33 | Votrax Bend | Number | Bend | Phrase |
| 34 | Votrax Raw | Number | Value | Pitch |
| 35 | Votrax Sing | Pitch | Length | Phoneme |
| 36 | SAM Bank 1 | Pitch | Bank | Phrase |
| 37 | SAM Bank 2 | Length | Bank | Phrase |
| 38 | SAM Text | Pitch | - | - |
| 39 | SAM Text Spd | Length | - | - |
| 40 | SAM Phoneme | Pitch | Position | Phoneme |
| 41 | SAM Phon Spd | Length | Position | Phoneme |
| 42 | SAM Phon Sing | Pitch | Position | Phoneme |
| 43 | SAM Words | Pitch | Length | Phrase |
| 44 | SAM Raw | Number | Value | Phrase |
| 45 | SAM Bend | Number | Bend | Phrase |
| 46 | Digitalker | Pitch | Length | Phrase |
| 47 | Digi Sing | Pitch | Length | Phrase |
| 48 | Digi Bend | Number | Bend | Phrase |
| 49 | Rsynth | Pitch | Length | Phrase |
| 50 | Rsynth List | Position | Length | Phoneme |
| 51 | Rsynth Phon | Pitch | Length | Phoneme |
| 52 | Rsynth Sing | Pitch | Length | Phrase |
| 53 | Klatt List | Position | Length | Phoneme |
| 54 | Klatt Phon | Pitch | Length | Phoneme |
| 55 | Klatt Ph Sing | Pitch | Length | Phoneme |
| 56 | Klatt Words | Pitch | Length | Phrase |
| 57 | Klatt Wd Sing | Pitch | Length | Phrase |
| 58 | Klatt Raw | Number | Value | Length |
| 59 | NVP Phoneme | Pitch | Length | Phoneme |
| 60 | NVP Words | Pitch | Length | Phrase |
| 61 | NVP Sing | Pitch | Length | Phrase |
| 62 | Compost | Start | End | Mode |
| 63 | Compost Frzn | Start | End | Mode |

### CV Matrix destinations

| Group | Destinations |
|---|---|
| **Voice 1**, **Voice 2** | Volume, Pan, Pitch, Speed, Drive, Delay Send, Cutoff, Flt Width, Resonance, Flt Morph, Flt V/oct, Start, Loop Start, Loop End, Slice, Trigger |
| **Macro Osc** (of each voice) | Harmonics, Timbre, Morph, Osc Decay, Model |
| **WORM** (of each voice) | Mode, X, Y, Z, Speed |
| **Delay** | Delay Time, Delay Pan, Dly Feedback, Delay Level |
| **Envelopes** (1 to 4) | Attack, Decay, Sustain, Release, Trigger |
| **LFOs** (1 to 8) | Level, Speed, Width, Probability |
| **Tape** | Tape Play, Tape Rec, Tape Next, Tape Previous, Track 1 to 4 Level |
| **Tempo** (for CVs only) | Tempo Clock |

At an Amount of 100 %, Pitch moves an octave up and down, and Cutoff five octaves. A trigger has to go above about 1 V.
