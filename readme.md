# **CTAG Strämpler**
This repository contains the firmware and the hardwaredesigns (CTAG and [Antumbra](http://www.antumbra.eu/)) of Strämpler.

!!**NEW**!! Strämpler firmware can now be built in the cloud using Github actions
!!**NEW**!! Strämpler can now run [CTAG TBD](https://github.com/ctag-fh-kiel/ctag-tbd) as alternative firmware! Enclosed in /bin folder!

![Strämpler harware UI](https://raw.githubusercontent.com/wiki/ctag-fh-kiel/ctag-straempler/img/straempler-boot.jpg)



**[The manual](MANUAL.md)**: the workflows and every option, with pictures of the screens.

## What it is:
- Half streamer, half sampler, therefore called Strämpler (close to German word of Strampler meaning romper suit).
- Allows streaming of large audio files from SD card (limit 2GB file size due to FAT32 used).
- A eurorack modular synth module with 22 HP width and an internet connection.
- A bridge to connect to [freesound.org](https://freesound.org), to play with samples within your modular synth setup.
- Allows tweaking of your sound just like you'd do with a sampler + *a modular synth*.
- Allows to parameter tweak and modulate sounds by control voltage (CV), employing a complex modulation matrix.

## Why it is:
- A group of audio enthusiasts enjoying coding and hardware making.
- The sexiness of sampling for sound design and synthesis.
- The (subjective) need to have more sampling modules in the eurorack modular synth domain.
- The (subjective) need to make eurorack more compatible with internet of things.
- Build a platform to learn, build and practise skills, and engage students.
- To allow anyone to understand technology by offering open access.
- To benchmark the capabilities of the WiFi/BLE enabled [Espressif ESP32](https://docs.espressif.com/projects/esp-idf/en/latest/#) platform and get a deep understanding of it.
- To squeeze and optimize code so that it can work on a small embedded system.
- Because we can.
- Because of some inspiration of the [Elektron Octatrack](https://www.elektron.se/products/octatrack-mkii/).

## Features: 
- 2 voice eurorack sample streaming module.
- Streaming of large sound files from SD-card (limited by FAT32 2GB).
- Internet connection to [freesound.org](https://freesound.org), allows to download files through freesound.org api onto SD-card of module.
- Four envelopes (ADSR), each with its own trigger, for a voice's volume or anything else in the CV Matrix; a voice can also do without one.
- A filter per voice (Voice > Filter), a state-variable filter after Mutable Instruments' stmlib: **Low-pass** or **High-pass** (12 or 24 dB/oct), **Band-pass** and **Notch** (Width in octaves), or **Morph** (Low-pass through Band-pass to High-pass). Cutoff 20 Hz to 18 kHz, Resonance up to self-oscillation (at 100 % it sings at the cutoff), Track (the cutoff follows the voice's pitch). Its response is drawn under the rows, with a dot at the cutoff the CVs and Track set now. CV Matrix: Flt Cutoff (+-5 octaves), Flt Width, Flt Res, Flt Morph and Flt V/oct (the cutoff follows a CV at 1 V per octave). Presets from before 2026-12 load with the filter's defaults (Low-pass, 1 kHz).
- Arbitrary playback speed adjustment (+/- 100%). 
- Pitching +/- 12 halftones, samples can be played e.g. using external gate / CV keyboard: pitch CV in semitones or continuous 1 V/octave, with a calibration of the CV inputs on the module (see [Pitch CV and calibration](#pitch-cv-and-calibration)).
- Distortion per voice (Voice > Distortion): Soft (tanh() saturation), Warm (asymmetrical, with even harmonics, also when driven hard), Fold (a wavefolder) or Crush (fewer bits and samples); Drive 1 to 100 (turn fast for bigger steps), Mix (from the clean sound at 0 % to all distorted at 100 %, where it starts; the clean one is as late as the distorted one, so nothing cancels out), Keep Level (the Drive changes the tone, not the loudness), and a CV that raises or lowers the Drive (CV Matrix: V1 Drive, V2 Drive). Soft, Warm and Fold run at twice the sample rate, for less aliasing (10 to 20 dB less from Drive 5 up). Switching the type, Keep Level or Snap crossfades over 6 ms (no click), and a retriggered note starts without the last note's tail; Warm takes out only the low end of its asymmetric part, so notes end without a thump. For Crush, Drive is its sample rate (shown in kHz; clockwise a higher rate, a cleaner sound), **Bits** is fixed at 1 to 16 (clockwise more) or, past 16, "with Drive" (12 bits down to 3 as the rate goes down), and **Snap** holds whole samples (the rate a whole fraction of 44.1 kHz: 22.05, 14.7, 11.025 kHz ...), hard, as old samplers did; without Snap any rate is possible and its steps are smoothed, without the extra aliasing of samples held for uneven lengths. Rows without effect for the type are grey.
- Long names that do not fit (the selected sound in a list, a Freesound sound's details, a voice's sound on the play screen) scroll while they show.
- Delay as send effect (stereo, ping pong, max delay time 1.5s), its time in ms or in note values of a tempo (BPM, tapped, or a clock at a CV input). Another time is gone to as on a tape, the echoes bending in pitch.
- External stereo input, with delay send, mix with voices.
- Reverb (from Mutable Instruments Clouds), a send effect: Level, Time, Damping, Diffusion; a send per voice and for the input.
- Chorus, stereo, with a send for each voice, the input and each tape track.
- Compressor on the whole mix: Amount, Mix, and Duck by a voice's trigger or the beat; it shows the gain reduction. And one for each voice.
- Recording of the input or the output to the SD card, a waveform editor with slices, and a Slice play mode (see [Recording and slicing](#recording-and-slicing)).
- A tape on the SD card: four tracks, 6 minutes, with undo, loops, overdubs and lifting and dropping of parts, mixed down onto a track or into a sound for a voice (see [Tape](#tape)).
- Modulation matrix, where many parameters can be modulated using external CV.
- The play screen shows each voice's sound as a waveform, with its playhead moving across it.
- Gate and latch modes for sample playback.
- An on-screen keyboard for names, WiFi and searches; values that take bigger steps as you turn the encoder faster.
- REST-API and web page for user file upload (service discovery by MDNS / bonjour); several files upload as one kit, a slice per file.
- 44.1kHz, 32 bit float internal resolution, 24 bit codec resolution, 12 bit CV input resolution sampled at 2KHz (yes, modulation in the audio range is possible to a certain extend), approx. 1ms DSP buffer latency  (32 words per channel).
- Approx. 100mA +12V / 10mA -12V power draw.

## Potential new features / current limitations / work to be done:
- Upload to freesound.org.
- Improved sound browser, browse by tag, browse by search.
- More testing of modulation.
- More effects.
- More performance optimization.
- Automatic voice alternation.
- Bug identification and fixing.
- Code refactoring to make things more beautiful.
- More user friendly interaction.
- Documentation / tutorials.
- Your ideas?

## How to engage yourself:
- Join the [enthusiastic developer](https://codewithoutrules.com/2018/11/12/enthusiasts-vs-pragmatists/) team on Github.
- Help build and spread the hardware module (and the word).
- Use Strämpler to create cool sounds and music and share them (with a link to us).
- More ideas?

## Words of caution: 
- CTAG Strämpler does contain bugs, it comes without warranty of any kind, none of the authors are liable to damages arising by the use of it.
- CTAG Strämpler is an intermediate to advanced project, both in terms of hardware and software design:
    - In order to build the hardware you need intermediate to advanced SMD soldering skills and respective tools. I.e. the PCB contains many 0604 SMD components as well as TSSOP packages and a QFN. However, with a bit of practise you will be able to DIY build your own module. Dare and be rewarded, tackle the frustration on the path, it's worth it. The idea of the platform is also to boost your soldering skills, it *CAN* all be done by hand.
    - The software is built using [Espressif IDF](https://esp-idf.readthedocs.io) using the C programming language. Intermediate knowledge of C is required to understand the code. Furthermore, some basic DSP algorithms are applied. A DSP newbie, however, could take the project to really get rolling and build up on DSP capabilities. CTAG Strämpler is ideal to try out and play with your own DSP algorithms.
- The [Espressif ESP32](https://en.wikipedia.org/wiki/ESP32) platform used for CTAG Strämpler is, with regard to its computational power and I/O capabilities, hard at its limit. We're squeezing the platform here and are already surprised, what one can get out of $5 chip in the year 2019. Surely, other DSPs / microcontrollers could do a better job, but do they allow for internet of things as easily?

## How to get started / user manual:
For this firmware see **[the manual](MANUAL.md)**. The original project has [Wiki pages](https://github.com/ctag-fh-kiel/ctag-straempler/wiki).

## Using the encoder
Turn to move, press to open or select, hold (0.4 s; More > Settings > Long Press: 0.25 to 1 s) to go back one step. A selected value changes as you turn: one step a click when you turn slowly, bigger steps when you turn fast, bigger still if you keep turning fast (switches, lists and the Pitch in semitones always move one step a click).

A page keeps its cursor row while you stay in its main-menu tab (into Filter and back to Voice, say); going back to the main menu starts each page at its top again. Rows that have no effect with the current settings are grey: Threshold unless Rec > Start is Threshold, and CV 1 and 2 in the CV Matrix (they are set in Voice > Pitch CV).

The bars beside the clock show the WiFi signal (all grey: not connected).

Where the module asks for text (the WiFi name and password, the API key, preset and bank names, Rename, the Freesound search) it shows a keyboard: the characters in groups (**abc**, **ABC**, **123** and symbols, as far as the input allows them) and the buttons **Cancel**, **Delete** and **Save** under them. Turn to a character and press to type it; press a group's button to show its characters. The keyboard goes round: one click back from the first character is Save. Holding the button cancels, as Cancel does.

## The Live page
Hold the button on the main screen to open it; hold it again to go back. It has the preset at the top and, for each voice, **Volume**, **Cutoff**, **Delay** and **Reverb** (the sends) with a bar.
- **Values**: turn to one, press, turn to change it, press again. A grey one has no effect now: its filter or effect is off.
- **Presets**: press on the preset's line, then turn to choose one: nothing changes while you turn. A press loads it, and you can turn on to the next one at once. If something has not been saved, the module says so, and a second press loads the preset all the same.
- **Out**, at the bottom, is the level of the whole output, left over right: yellow from -12 dB, red just below the limit.

**CLIP** in red in the clock's place, on every page: the output was over its limit, where it is cut off and distorts. It goes out 2 seconds after the last time. The voices, the effects and the tape add up, so two loud voices can do it: turn down Volume, a send or a track.

## The Voice page and the sends
Play > Voice 1 (or 2) has the voice's Volume, Pan, Pitch, Pitch CV, Speed, **Delay Send**, **Reverb Send**, **Chorus Send** and **Trigger**, and below the line the pages **Source** (what the voice plays: a sample, the Macro Osc, the WORM or Link, and its settings; for a sample **Sound**, where a press opens Freesound or My sounds and the chosen sound plays at once, and its play mode), **Filter**, **Envelope** and **Distortion**.

With a sample, Source has its play mode: **Mode** (Single Shot, Loop, Ping Pong or Slice), **Start**, **Loop Start**, **Loop End** and **Loop Position**. The frame below them shows the sample's waveform, with the start in green and the loop in red. In Slice mode the frame shows the slices (set in Rec > Edit), with the one played last lit up.
- The **sends** set how much of the voice goes into the delay, the reverb and the chorus. Turn the effects themselves on under Play > Effects; while one is off, the send says so: `40 % (Delay off)`. External In has the same three sends, and the Delay, Reverb and Chorus pages show all three of theirs (V1, V2 and In Send).
- **Compressor** (Play > Effects) works on everything together, just before the output: voices, input, delay, reverb and tape. **Amount** brings loud and quiet closer and makes the whole louder again; **Mix** puts the untouched sound beside it; **Duck** pushes everything down at each trigger of voice 1 or 2 (**Duck by**; that voice itself stays: a kick there makes room for itself) or at each beat, and lets it come back within the beat. **V1 Amount** and **V1 Mix**, **V2 Amount** and **V2 Mix** are compressors of the voices' own, after the filter and before the sends; they work with the main one off, at 0 % they are off, and a voice's Volume does not change what they do. **Reduction** shows how much it holds back. It is saved with the preset. A take on the tape from Mix is without it, one with Rec has it.
- **Chorus** (Play > Effects) is a send effect like the delay and the reverb: **Rate** (0.05 to 6 Hz), **Depth**, **Width** (0: mono, 100 %: left and right swing against each other), and the sends **V1**, **V2** and **In Send** (the same as **Chorus Send** on the Voice and External In pages); a tape track has its **Chorus Send** in the tape's Mixer. All sends are 0 at first. Only the moving copy comes out of it, beside the untouched sound. It is saved with the preset (a tape's sends with the tape).
- **Tempo** (Play > Tempo): **BPM** (20 to 300), or press **Tap** in time. With a CV on **Tempo Clock** in the CV Matrix (Destination > Tempo) the tempo follows the pulses at that input instead (0 to 5 V; a pulse begins above about 1 V; the amount plays no part); **Pulses a Beat** says how many a quarter note has (1, 2, 4 or 24). The page shows the tempo, the clock's input and whether it runs; when it stops, its last tempo stays. The BPM and the clock's input belong to the preset, the pulses to the module.
- **Link** (Play > Tempo > Link): On, the module shares its tempo and beats over WiFi with Ableton Live, Move, Push and other apps with Ableton Link, and a tempo set here or there is everybody's. A clock at a CV input goes before it. The page shows how many devices there are and the tempo.
- **Live's sound in a voice** (Play > Voice 1/2 > Source > **Link**; Live 12.4 or another device with Link Audio, turned on there in the Link settings): the voice plays a channel of it instead of a sample, by its trigger and envelope and through its filter, distortion and sends; Pitch and Speed do nothing to it. Link comes on by itself for it. **Sound from** chooses the channel (a track, a return or Main; one for both voices), **Delay** how late it is played: **1 beat**, **2 beats** or **1 bar** (of 4 beats) late, so that it is in time with the module's own beats, and with a bar Live's first beat is on the module's first beat; or 100 to 500 ms, as soon as the WiFi allows, not on the beat. A bar fits from about 40 BPM up; where there is no memory for it, half of it is taken and the page says so. The module's sound does not go to Live.
- **Delay > Note** sets the delay's time in note values, from 1/32 to 1/2 with dotted notes and triplets; Off: **Time** in ms, as before. The delay holds 1.5 s: a note that would last longer is halved until it fits, and the page says which one plays (`1/2 (as 1/4)`). Another Time or Note, a CV on Delay Time or another tempo moves the echoes there as a tape does: up in pitch to a shorter time, down to a longer one, by an octave at the most.
- **Trigger**: **Hold** plays while the trigger is high, **On/off** starts with one trigger and stops with the next.
- **Envelope** opens the envelope that shapes the voice's Volume (at first Envelope 1 for Voice 1, Envelope 2 for Voice 2), or the list of them if it has none (Envelopes, below).
- **A voice without an envelope** on its Volume sounds on: a trigger starts it afresh at full level, and the trigger's end does not end it. A sample without a loop waits for its trigger and plays to its end; a loop, the Macro Osc and the WORM sound by themselves, from power-on and when a preset is loaded, for an LFO, a CV or Volume to shape. To stop one, set Trigger to On/off (the next trigger stops it), turn Volume to 0 or give it an envelope. With **More > Settings > Voice Start: On trigger** they wait for a trigger too.

## Presets
Preset > Presets loads and saves everything on the Play pages and, since December 2026, **the two voices' sounds** (by name; the sounds themselves stay in their folders). A preset saved before that leaves the voices the sounds they have; save it again to add them. If a preset's sound is no longer on the card, the module says which one, and the voice keeps its sound. Renaming a sound on the module or the web page changes its name in the presets too.

A `*` after the preset's name means something has changed since it was loaded or saved. **Load** then asks first: turn to **Yes, load it** to go on without the changes. After switching on, the voices have the sounds they had last.

## Pitch CV and calibration
CV 1 sets the pitch of Voice 1, CV 2 that of Voice 2. Choose how under Play > Voice 1 (or 2) > Pitch CV:
- **OFF**: the CV does not change the pitch.
- **Semitones**: the pitch moves in whole semitones (1 V/octave, rounded to the nearest note), as the original firmware did.
- **V/oct**: continuous 1 V/octave, for glides and microtonal playing.

At **+2 V** (a keyboard's C2) a sample plays at its own pitch; +3 V plays it an octave up, +1 V an octave down. The CV 1/2 inputs read about -1.5 V to +5.5 V. The playback goes up two octaves at most (+4 V; higher voltages stay there) and down to 3½ octaves at -1.5 V. Above a sample's own pitch the samples stepped over are averaged rather than dropped, which keeps most of the aliasing (harsh tones folding back from above half the sample rate) out of the high notes. The Pitch setting transposes on top of the CV, down to five octaves in all.

Every module's CV inputs are a little off (resistor tolerances), typically by 1-2 % in scale and some tens of millivolts at 0 V: uncalibrated, notes can be tens of cents out. To calibrate, you need a keyboard or MIDI-to-CV that puts out 1 V at C1 and 3 V at C3:
1. More > Calibrate CV > Start.
2. Unplug CV 1, 2, 3 and 4 and press Measure (this measures each input's 0 V).
3. Patch the pitch CV into CV 1, hold C1 and press Measure; then hold C3 and press Measure. The module shows CV 1's result.
4. Do the same for CV 2, or choose Skip CV 2.
5. Choose Save.

The module rejects a measurement that does not fit (a jack not unplugged, a note not held steadily, an input clipped, a scale more than 10 % from the expected one) and says why; a long press leaves without saving. The calibration is stored on the SD card as `CVCAL.JSN`, loaded at every start, and independent of the presets. More > Calibrate CV > Reset to the defaults removes it. Calibrated, a module tracked C1 to C3 within 2 cents (the input's resolution is about 2 cents a step).

## Recording and slicing
**Rec** records to the SD card's User folder as `REC_0001`, `REC_0002` and so on; nothing is overwritten, and a recording appears under Play > Voice 1/2 > Source > Sound > My sounds once it is finished. The Rec screen shows a level meter of the source. Its settings:
- **Record**: press to start (or, with a gate or threshold start, to arm), press again to stop or cancel. A recording goes on when you leave the screen; the top bar shows it.
- **Source**: **Input** (the stereo input jacks), **Output** (the module's own mix, for resampling), **Voice 1** or **Voice 2** (that voice alone, as it goes into the mix: with its envelope, volume, distortion, filters and pan, without the delay), or **Voice 1 raw** / **Voice 2 raw** (the voice's sound before all of those: a Macro Osc voice's bare oscillator, a sample as it plays).
- **Start**: **Press**, **Gate 1** or **Gate 2** (records while the gate is high), **Threshold** (starts when the source gets louder than the Threshold setting, in dB), or **Play** (the press plays the source voice, holding its gate for the whole recording, and records it from the note's first sample: a Macro Osc note rendered into a sample; with Source Output both voices play).
- **Format**: **Stereo** or **Mono**.
- **Max length**: 5 s to 300 s; the recording stops there (with Start Play, the note's length).
- **Then**: **Nothing**, **Voice 1** or **Voice 2**: that voice plays the finished recording at once, wherever the menus are.
- **Monitor**: hear the input on the outputs while the Rec screen is open (Source Input only; grey otherwise).
- **Edit**: the sound editor (below).

**Rec > Edit** lists your User sounds in name order (after a recording it opens on the new one), and two more entries: **+ Copy a sound** (copies a Freesound or User sound into the User folder, to edit it without touching the original) and **+ Make a kit** (joins up to 16 sounds into one, with a slice at each joint). Choose a sound to see its waveform: turning moves the cursor; pressing opens the actions:
- **Turning: cursor > zoom** switches turning to zoom (each step halves or doubles the view around the cursor) and back.
- **Play the slice** under the cursor, all of it (press again to stop).
- **Add a slice here**, **Delete the nearest slice**, **Clear the slices**.
- **Set the start here**, **Set the end here**, **Reset start and end**.
- **Grid: 4, 8 or 16 slices** (equal parts), **Auto slices: few, more or many** (at the sound's attacks).
- **Trim to a new file** (start to end, slices kept), **Rename the file**, **Delete the file**.

A sound has up to 32 slice markers, kept in its description file (`.JSN`); a voice playing the sound picks up changes at once. In **Slice** play mode (Play > Voice 1/2 > Source > Mode) a voice plays one slice per trigger: the next one each time, or the one a CV picks when a CV Matrix row has **V1 Slice** or **V2 Slice** as its destination (0 V picks the first slice; the amount sets how far the CV reaches). WAV downloads from the web page carry the slices as cue markers.

## Tape
**Tape** is a four-track recorder on the SD card, in mono with level, pan and sends to the delay and the reverb for each track; two tracks can be one stereo track (Set > Tracks). It plays beside both voices. A tape is 6 minutes long and holds up to 30 minutes of recordings (as much as fits on the card in one piece, 5 minutes at the least): what a take replaces stays there for Undo.

The page shows the tape's place (time, and bar.beat at the tempo of Play > Tempo), 32 beats of the four tracks with their waveforms, and the loop in green. The bar along the lower edge is the level of what Rec records (or would), so it can be set before a take: yellow from -12 dB, red just under full scale. During a take the page says **too loud** when it was cut off. A turn chooses, a press does it:
- **Play**: starts and stops. The first press, with no tape yet, opens the list: **New tape** makes `TAPE_01`, `TAPE_02` and so on.
- **Rec**: records onto the chosen track, and starts the tape if it stands. Pressed again while it plays, it punches out and the tape goes on.
- **<<**: back to the loop's start, or the tape's.
- **Go**: press, turn to move along the tape by beats (or Set > Grid; turned fast: by bars), press. While the tape plays it jumps once, when the turning has ended. A long press stops the tape and leaves Go.
- **Trk**: press, then turn through the tracks, their mutes and their levels. **Track 1** to **4**: a press takes it for Rec (not during a take) and a white bar on the left marks it. **Mute 1** to **4**: each press mutes the track or lets it sound again, and its level stays. **Level 1** to **4**: press, turn, press. A long press leaves.
- **Loop**: press, turn to **on**, **off**, **set start and end**, **trim by 10 ms**, **start at the sound**, or **in here** or **out here** (at the tape's place, on the beat: for setting it by ear while it plays), press. To set start and end: turn to move the loop's start (its length stays), press, turn to move its end, press; by beats, turned fast by bars, and the page follows. Trim goes the same way in steps of 10 ms (turned fast: bigger ones), for a silence at the start of a recording, say. Start at the sound does that by itself: the loop, as long as it is, moves on to where its first sound starts (in the tracks that are not muted; not while it records). A long press leaves the loop as it was. A loop is at least a second long. Rec goes on through a loop's jumps, and each pass hears the one before.
  - **Next part** and **previous part** (one and two clicks back from **off**) move the loop by its own length, to play a verse and a chorus that are one after the other on the tape. While the tape plays, the change waits until the loop comes round, so it stays in time; the page says so, and more presses meanwhile move it further. Into the next part the tape simply plays on, and a recording goes on with it. If the tape stands, it goes to the part's start. The choice stays there for the next press, also when you come back to Loop; a long press leaves.
- **Edit**: press, turn to what is to be done, press. Not while it records. A long press leaves.
  - **Lift** takes a part away and keeps it, **Copy** keeps it and leaves it there: **the take here** (the one at the tape's place on the chosen track), **the loop** of the chosen track, or **the loop, all tracks**.
  - **Drop** puts down what was lifted or copied last, at the tape's place, instead of what is there; as often as you like, on any track. If the tape stands, it goes on to the end of the part, so that the next one follows on. While it plays, the part goes to the nearest beat. Of all tracks: only the tracks change that the part has something of. It is forgotten when the tape is closed.
  - **Split** cuts the take at the tape's place in two, for lifting one of them.
  - **Redo** takes an Undo back.
- **Undo**: the last eight takes, edits and mixes onto a track; in a loop each pass is a take. Not while it records. No edit changes a recording.
- **Set**: the settings below.

**Set** has:
- **Source**: Voice 1, Voice 2, Input, or Mix (all that is heard but the tape).
- **Record**: **Replace**, or **Add** (overdub: the new sound on top of what is on the track).
- **Mixer**: a page with a track's **Level**, **Pan**, **Delay Send**, **Reverb Send** and **Chorus Send** (its first row chooses the track, or stereo pair; at first it is the one Rec goes to). Level turned below 0 mutes the track. (Trk on the tape's page has the level and the mute too.) The sends go into Play > Effects' delay and reverb, which have to be on; they follow the track's level, pan and mute, are saved with the tape, and start at 0. What comes back from the effects is in the module's mix: a take from **Mix** has it, a **Mix down** is made from the tracks alone, without it.
- **Buttons**: **Voices**, or **Tape**: while a tape is open, trigger 1 starts and stops it and trigger 2 records for as long as it is held. The voices are then played by V1 and V2 Trigger in the CV Matrix, and the Play screen says **Triggers: tape** in its last line.
- **Start**: at once, on the beat (of the clock, or the tempo), or **Rec: on a trigger**: Rec waits for the next trigger of the voice it records (Input and Mix: of either voice), so that the recording begins with the sound. If the tape stands, it starts with it. Trigger 2 as the tape's button records at once all the same.
- **Count-in**: **Off**, 1 or 2 bars: Rec on a standing tape gives a click on each beat first (of Play > Tempo or the clock) and starts with the beat after them. The clicks are heard at the outputs, not recorded. Not with Rec on a trigger, nor when the tape already plays.
- **Loop fade**: **Off**, or 10 to 100 ms: the loop's end fades over into what lies on the tape before its start, for pads and held notes. The first beat keeps its attack. A track with nothing recorded there, or a loop from the tape's very start, does not fade: it would only fall silent. (Off: a jump still does not click.) Mix down has the fade too.
- **Grid**: 1 bar, 1 beat, 1/2 or 1/4 beat: the steps of Go and of the loop's start and end, and what **in here**, **out here** and Drop on a running tape go to. Finer than a beat, places are shown as bar.beat.quarter.
- **Mix down**: the loop, or without one all of the tape, as a stereo sound `TAPE_0001`, `TAPE_0002` ... in My sounds. **Mix down to** puts it into a voice at once, or onto a track of the tape, to free the others: all that is heard, in mono (so without the pans), goes onto that track and is gone from the tracks it came from; a muted track stays as it is, unless it is the one the mix goes to. It is one step, and Undo brings all of them back. If the track has nothing else on it, it then plays at 100 %, in the centre; otherwise its level and pan stay as they are. Pressed again: stops it. **Too loud**: the mix was over full scale somewhere; Undo (or delete the sound), turn the levels down and mix again.
- **Tracks**: **4 mono**, or tracks 1 and 2, 3 and 4, or both as a **stereo** track: 1+2 is then one track to choose, with left and right on a lane each. Rec records both sides (of a voice, the input or the mix), and mute, level, lift, copy, drop, split and undo go for both; Pan is the balance; a mix onto it is in stereo. It belongs to the tape and is done when the row is released; the tape stops for it. Back at 4 mono nothing is lost: the two sides are two tracks again. A take in stereo uses twice the room, and can be 10 minutes long at the most. A mono part dropped on a stereo track goes to both sides; a stereo part goes only onto a stereo track.
- **Tapes**: open another, make a new one, copy, rename, close or delete the one that is open. A name has up to 16 letters, digits, - and _; the tape can play on, and its Undo steps stay.

**Copy** makes another tape with what is on the open one (`TAPE_01` becomes `TAPE_02`, `VERSE` becomes `VERSE_2`), to try something on it, say. The tape stops for it, and stays the open one; the copy is framed in the list, and a press opens it. It has no Undo steps. Pressed again: stops copying. Triggers and buttons for the tape do nothing meanwhile, as during a mix down.

**The tape by CV**: Play > CV Matrix has a group **Tape**, for CVs, LFOs and envelopes, with a tape open:
- **Tape Play**: each trigger starts or stops the tape. **Tape Rec**: records while it is high, on a tape that plays. **Tape Next** and **Tape Previous**: each trigger moves the loop by a part, as in Loop; a sequencer can so switch from verse to chorus. A trigger is above about 1 V at an amount of 100 %.
- **Track 1 Level** to **Track 4 Level**: as a voice's Volume: a CV turns the track down, an LFO goes up and down from the setting (to 200 % at the most), an envelope opens it from silence, or ducks it with a negative amount. A mix down has the levels as set, without this.

The tape stands still while it mixes down. A card read or write that fails is tried again while there is sound in hand; if the card goes on failing the tape stops, and the page says so. If it says that the card was too slow, there were gaps or a take ended early; what was recorded until then is kept.

## LFOs
Play > LFOs has eight LFOs. What each one moves, and how far, is set in the CV Matrix, where **LFO 1** to **LFO 8** have rows below the CVs (turn on past CV 8: the page scrolls).
- **Shape**: Sine, Triangle, Saw up, Saw down, Square or Random (a new value each cycle).
- **Width**: how much of the cycle Square is high, 1 to 99 %.
- **Range**: **Bipolar** goes up and down from the parameter's setting, **Unipolar** only up from it (with a negative amount: only down). On Volume it goes up to 200 %, as the setting does, on the sends to 100 %.
- **Speed by** Hz or Clock. By **Hz**: 0.01 to 30 Hz. By the **Clock** it follows Play > Tempo (the BPM, or the clock at a CV input) and Speed is a multiplier or divider of the beat: x8, x4, x3, x2, x1, /2, /3, /4, /8, /16, /32 or /64 (one cycle in 64 beats). It stays locked to the clock's pulses.
- **Phase**: where in its cycle it is, 0 to 355 degrees. Two LFOs by the same clock, or with the same Hz and the same Restart, run together, so the Phase sets how far one is ahead of the other.
- **Probability**: the chance, 0 to 100 %, that a cycle comes at all, decided anew for each one. One that does not come leaves the parameter at rest (Square stays low, Random keeps its value).
- **Restart**: Off, or Trigger 1 or 2: each trigger of that voice begins the cycle again. An LFO that itself triggers a voice is restarted by the trigger inputs only.
- **Level**: how far it goes, 0 to 100 %, on everything it moves at once.

**Rhythms**: with **V1 Trigger** or **V2 Trigger** as its destination an LFO plays the voice, beside the voice's trigger input. Take Square by the Clock: Speed sets the notes (x4: sixteenths, /4: one a bar), Width their length (with the voice's Trigger on Hold), Phase moves them off the beat, and Probability leaves some out. The voice plays while the LFO times its **Amount** is above about a fifth of its height, so Square needs more than 20 %; a negative amount plays the low part of the cycle instead. A CV on these destinations is one more trigger input (above about 1 V at 100 %).

On **Pitch** an amount of 100 % is an octave up and down (1 %: 12 cents), beside the Pitch CV; on **Speed**, from a standstill to twice as fast. The LFOs belong to the preset.

## Envelopes
Play > Envelopes has four envelopes, not tied to a voice. What each one moves, and how far, is set in the CV Matrix, where **Env 1** to **Env 4** have rows below the LFOs. In a new preset Envelope 1 is on V1 Volume and Envelope 2 on V2 Volume; presets from before the four envelopes load that way, with their voices' envelopes in 1 and 2. Firmware 0.2 loads a preset saved here with the envelope that is on each voice's Volume, without the others and what they move.
- **Attack**, **Decay**, **Release**: 1 ms to 10 s; **Sustain**: 0 to 100 %. The curve is drawn below.
- **Trigger**: **Voice 1** or **Voice 2** (that voice's notes, as its trigger input, its Trigger setting and the CV Matrix make them), **Either voice**, or **CV Matrix only**: **Env 1 to 4 Trigger** are destinations there, for a CV or an LFO, and work beside the voices too.
- On **Volume**, and on the sends, the setting is the envelope's loudest point: it opens the sound up to it and closes it again. The amount says how far down it closes: at 100 % to silence, and the voice ends there; at 50 % to half, and the voice sounds on. A negative amount does the reverse: at -100 % the sound goes away while the envelope is up, so that Voice 2's trigger can duck Voice 1. LFOs are added to the setting first, then the envelope shapes the result.
- Everywhere else it goes from the setting up (with a negative amount: down) and back. **V1 Cutoff** at 60 %: three octaves up.
- An envelope opened by another voice's trigger lets a loop, the Macro Osc or the WORM be heard without a trigger of its own; a sample without a loop needs its own trigger to begin.

The envelopes belong to the preset. Their Attack, Decay, Sustain and Release are destinations as well, and so are each LFO's **Level**, **Speed** (100 %: 16 times as fast, or by the clock six steps), **Width** and **Probability**: an envelope on **LFO 1 Level**, say, lets a vibrato come in slowly, from none up to the Level set.

## CV Matrix
Play > CV Matrix routes CV 1 to 8, the LFOs and the envelopes to the sound's parameters. Each row shows its source live as a bar, which also helps to find the right cable (an LFO's or an envelope's bar moves once it has a destination). Press on a row, then turn to **Amount** or **Destination** and press:
- **Destination** opens a list: first the group (Voice 1, Voice 1: Macro Osc, Voice 1: WORM, the same for Voice 2, Delay, Envelopes, LFOs, Tempo, or None), then the parameter. (Here and in every list longer than the screen, the bar at the right edge shows where you are.) A press applies it; a long press goes one step back with nothing changed. For a source that moves something already, the list of groups ends with **+ Another destination**: a further row for the same source, its name in grey, with an amount of its own (16 of these in all). To take a row away, choose None.
- A destination can have several sources too; the list says which ones it has. What they do is added up; CVs on Volume, a send or Speed each turn it down further (a CV on Volume makes an LFO's tremolo quieter, too). Several on a voice's Trigger each strike it. Tempo Clock takes one CV only.
- **Amount** goes from -100 % to +100 %. A negative amount turns the CV round: what a rising CV raised, it now lowers.
- A CV on **Speed** also sets the direction: below its middle the sound plays backwards. At 0 % it changes nothing.

CV 1 and 2 always set the pitch of Voice 1 and 2 (Play > Voice > Pitch CV). CV 3 to 8 can bend it: on **Pitch** an amount of 100 % is an octave up and down, as with an LFO.

On the [Antumbra](http://www.antumbra.eu/) version of the module, CV 6 and CV 7 are the other way round: turn on **More > Settings > Swap CV 6/7** (off by default).

## Choosing a sound for a voice
Play > Voice 1/2 > Source > Sound > Freesound or My sounds lists the sounds; a press gives the framed one to the voice. With **More > Settings > Preview: On**, the framed sound plays as you turn (its first 3 seconds, once you stop turning for a moment), mixed into the output while the voice keeps playing its own; a press or hold stops it. A Freesound sound plays this way once it has been decoded, i.e. after it has been in a slot. A damaged MP3 plays on after the damage; one without any sound that can be decoded is reported as failed.

## Macro Osc
Each voice plays a sample or the **Macro Osc**, a macro-oscillator with 24 models (Play > Voice 1/2 > Source; its settings are below it on that page). In the CV Matrix, **V1/V2 Harmonics**, **Timbre**, **Morph**, **Osc Decay** and **Model** move its settings: 0 V (or a pot's middle) leaves the menu's value, a positive or negative CV adds to or takes from it, as far as the row's amount allows. **Model** is taken at each trigger; at 100 % a full-scale CV reaches all the models above or below the one set in the menu.

## WORM
The third choice of Play > Voice 1/2 > Source is the **WORM**: 64 modes of old speech synthesizers (Speak & Spell, Intellivision, Votrax, SAM, Digitalker, Rsynth, Klatt, NVP), from Martin Howse's ERD/WORM. Both voices can play it, each with its own settings.
- **Mode**: the synthesizer and what it says. The play screen shows the mode and the live waveform.
- **X**, **Y**, **Z**: what they do depends on the mode, and the page says it, e.g. *X Pitch*, *Y Length*, *Z Phrase*. In the Raw and Bend modes X picks one of the synthesizer's inner values (*Number*) and Y sets it, so many can be moved one after another.
- **Values** (in the Raw and Bend modes) shows all of those inner values as bars: turn to choose one, press and turn to change it, and the last place puts them all back. Presets keep them (not what X and Y have moved since).
- **Text** (in the Text modes): what the synthesizer speaks, up to 32 characters. The next trigger starts it. Presets keep it.
- **Speed**: pitch and time together, 13 % to 400 %; 100 % is as recorded. The Voice page's Pitch, Pitch CV and Speed change it too, as they do a sample's, but its normal speed is at **0 V**, not +2 V: with nothing in the CV jack it speaks as recorded. Speed moves that point, and shows it in octaves (one for each volt): at *25 % (-2 oct)* the WORM follows the same CV as a sample, with room for four octaves upwards. The heavier modes stop earlier, at what the module can work out in time: NVP, Digitalker and Rsynth at 200 %, most Votrax modes at 300 %, and somewhat below that while the other voice plays the Macro Osc. With the WORM on both voices, modes 12 and 13 (Speak & Spell) and 54 to 58 (Klatt) stop at 200 %, and the page says *200 % (2 WORMs)*.
- **Play**: *Loop* says the phrase or phoneme again and again, as long as the envelope lets it be heard; *Once* says it one time for each trigger, then is silent, however long the envelope's Release is. The modes without an end (the four Raw modes of Speak & Spell and Votrax, Klatt Raw, Intelli Bend and Compost) always loop. Presets keep it.

A trigger starts the phrase or phoneme again. In the CV Matrix, **V1/V2 WORM Mode**, **X**, **Y**, **Z** and **Speed** work as the Macro Osc's settings do; Mode is taken at each trigger. The two **Compost** modes play back pieces of what that voice's WORM has said before.

## Uploading sounds and kits
The web page's address is shown under Get > Upload and More > About; turn on to About's third page for a QR code that opens it on a phone. The page shows the firmware, the card's free space and the network at its top, and has a ▶ player for each of your sounds and each Freesound result (Freesound's previews play from freesound.org). The Freesound API key and the boot logo are under **Setup**, at the bottom. It follows the browser's dark mode.

The module's web page uploads sounds into the SD card's User folder; any audio file the browser can play (WAV, MP3, FLAC, OGG, ...) is converted to the module's format before it is sent, and a WAV file's cue markers become slices. Choose several files (2 to 16) to upload a **kit**: they are joined, in the order of their names, into one sound with a slice at each joint, so in Slice play mode slice 1 is the first file, slice 2 the second, and so on. Give an uploaded sound to a voice with the page's **Voice 1** and **Voice 2** buttons (after the upload, or in the list under Your sounds; the voice plays it at once), or on the module under Play > Voice 1/2 > Source > Sound > My sounds. A sound downloaded from Freesound gets the same buttons. Your sounds can be **renamed** and **deleted** in that list too: a renamed sound stays with its voice, a sound that a voice has now cannot be deleted, and neither works while a sound is open in the module's waveform editor.

The module needs your WiFi for this: More > Settings > WiFi name lists the networks it finds; choose yours and enter its password. The change applies when you leave Settings.

To search Freesound, the module needs an API key of your own (free, from [freesound.org/apiv2/apply](https://freesound.org/apiv2/apply)): paste it under **Setup > Freesound API key** on the web page, or enter it with the encoder under More > Settings.

## Build instructions
The easiest way is to create a fork on Github from this repository. Then make sure GitHub Actions are activated for your fork by going to the corresponding tab at your fork and clicking on the green button.
Every time you push new commits into your fork (master or dev branch) the action will build a new draft release, which will upon successful run of the action be available at your fork's release tab.

If you want to build on your own system, you can use a virtual development environment image with Docker (see here for [ESP IDF Docker instructions](https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-guides/tools/idf-docker-image.html)). 
Here are some steps:
- Install [Docker](https://www.docker.com/)
- Install [Git](https://git-scm.com/)
- Open a command line shell
- Clone the Strämpler repository and submodules with ```git clone --recurse-submodules https://github.com/ctag-fh-kiel/ctag-straempler.git``` and change into it with ```cd ctag-straempler```
- Build the firmware with ```docker run --rm -v $PWD:/project -w /project espressif/idf:v5.5.6 idf.py build```

You can edit the source files using any IDE / text editor you like.
## Flash instructions
- Either download the firmware from the Github release tab or use your own
- Install [ESP Tool](https://github.com/espressif/esptool)
- Adapt the [Firmware flash script](https://github.com/ctag-fh-kiel/ctag-straempler/blob/master/bin/flash.sh) to your system needs and flash the firmware
- **Coming from a version before 0.1:** flash the partition table too, once (the app's partition grew from 2 to 4 MB). The script, and the command below, always do. Settings and sounds stay: they are on the SD card.
- Or, in the folder with the release's three files, with your own port: ```python -m esptool --chip esp32 --port PORT -b 460800 write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB 0x1000 bootloader.bin 0x8000 partition-table.bin 0x10000 ctag-straempler.bin```

## Hardware
All hardware design can be found [https://github.com/ctag-fh-kiel/esp32-eurorack-audio](https://github.com/ctag-fh-kiel/esp32-eurorack-audio).

## Links
- [Demonstration videos on YouTube](https://youtu.be/zmj8tKPHV8g).

## Licenses:
- Hardware is licensed under [Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International (CC BY-NC-SA 4.0)](https://creativecommons.org/licenses/by-nc-sa/4.0/).
- Software licenses, see [license](LICENSE) file. The Macro Osc (Plaits), the reverb (Clouds) and the voice filter (stmlib) come from [Mutable Instruments](https://github.com/pichenettes/eurorack), the QR code from [Nayuki's generator](https://www.nayuki.io/page/qr-code-generator-library), all under the MIT license.
- The WORM's speech synthesizers come from Martin Howse's ERD/WORM and are not all under the same terms (the NVP modes: GPL version 2 only; SAM and the speech data of the old chips: no licence known): see [its readme](components/worm/README.md).
- Freesound license: [Freesound.org API terms](https://freesound.org/docs/api/terms_of_use.html) and [here](https://freesound.org/help/tos_api/) as well as the [freesound website terms of use](https://freesound.org/help/tos_web/).
- Don't forget to obey the license of the respective sound files used in your music. License details are shown for the individual sound file in your CTAG Strämpler sound browser, including the sound file authors name.

## Who made this happen:
- The team of [CTAG (Creative Technologies Arbeitsgruppe) at Kiel University of Applied Science](https://www.creative-technologies.de), including:
    - Robert Manzke
    - Phillip Lamp
    - Niklas Wantrupp
    - With kind support for the front panel design by David Knop from [instruments of things](http://www.instrumentsofthings.com/).
- [Antumbra](http://www.antumbra.eu/)
- More people like you :)
