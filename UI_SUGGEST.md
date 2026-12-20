# User interface review: suggested improvements

Reviewed 2026-12-20, branch `synth-engines` with the CV destinations for the Macro Osc.

**How:** about 40 module screens captured in the simulator, plus the menu code and the
web page's code. **Not covered:** how the encoder feels and how the screen reads on the real module,
and the web page was read as code, not tried again in a browser. Done since: 1.1, 1.2, the voice titles and the sounds' names on the play screen (4). The rest is open.

Size: **S** = a few lines, **M** = one page or handler, **L** = several pages or new storage.

## The short list

| # | Suggestion | Why | Size |
|---|---|---|---|
| 1 | Fix the crash in Preset > Banks on a quick second press | the module would restart mid-performance | S |
| 2 | Fix Trig Type being ignored after a long press | the screen says Latch, the voice plays Gate | S |
| 3 | Ask before Delete, Reset and Save over a preset | one press loses work, no undo | S-M |
| 4 | Turn faster = bigger steps | some values need hundreds of clicks | M |
| 5 | Say which voice a page belongs to | the two voices' pages look identical | S |
| 6 | Show the sound's name on the play screen | it shows only "Mode: Single Shot" | S |
| 7 | Pick CV destinations in two steps, apply on press | 48 in one list, each one heard in passing | M |
| 8 | Assign, rename and delete sounds on the web page | they need the module's encoder today | M-L |

I would do 1, 2, 5 and 6 first: small, low risk, noticed every day. Then 3 and 4.

## 1. Bugs found

**1.1 (fixed 2026-12-20) Preset > Banks: a quick second press crashes.** The list of banks is read only when the
500 ms long-press timer fires. A press before that uses a list that does not exist yet
(`menutft.c:726`, from `menu.c:3155`). Reproduced in the simulator: null pointer, program
ends. On the module this should be a crash and restart; not tried there.
*Fix:* read the list on entering the page, or ignore presses until it is there. The Presets page
loads the same way: a quick press there did not crash, but it should get the same fix.

**1.2 (fixed 2026-12-20) Trig Type: Latch is not applied when you leave with a long press.** The setting reaches
the audio only on the short press that releases the value (`menu.c:1661`). Reproduced: turn to
Latch, long press; the page shows Latch, a trigger still behaves as Gate.
*Fix:* apply it on each turn, like the other values.

**1.3 A long press on the Voice page leaves at once, even while a value is selected.** Filter,
ADSR, Playmodes, Macro Osc, Delay and External In release the value first and leave on the
next long press. *Fix:* do the same here; that also covers 1.2's path.

## 2. Protecting work

- **Confirm what cannot be undone.** Preset Delete, Save (over an existing preset), Reset and
  bank Delete act on one press. A "No / Yes" row starting on No is enough; unused texts for
  one already exist (`choices[]` in `menu_items.c`). (S-M)
- **Show unsaved changes.** Nothing says the sound differs from the loaded preset, and settings
  that are not in a preset are gone after power-off. A `*` after the preset's name, on the Preset
  page and the play screen. (M)
- **Say why something failed.** Deleting the loaded preset or bank only flashes; the reason goes
  to the serial log. Saving a new preset into a full bank (30) shows nothing. Entering Slot >
  User with no sounds silently goes back. One line of text each. (S)

## 3. Speed of use

- **Encoder acceleration.** Every click is one fixed step. Clicks needed today:

  | Value | Step | Clicks end to end |
  |---|---|---|
  | Playback Speed | about 0.1 % | 2048 (1024 from 0 to +100 %) |
  | Delay Time | 2 ms | about 750 |
  | Filter Base, Width | 1 of 512 | 511 |
  | Attack, Decay, Release, Drive, Q | 1 of 256 | 255 |
  | Volume | 1 % | 200 |

  Time between clicks gives the speed: slow stays at one step, fast takes 5 to 20. Switches and
  lists (models, destinations) should keep one step per click, or have a smaller limit. (M)
- **Playback Speed shows whole percents but moves in tenths**, so about ten clicks seem to do
  nothing. Show one decimal, or step by 1 %. (S)
- **Remember the place.** Leaving a page puts the cursor back on its first row, so
  comparing the same setting on Voice 0 and 1 means finding it again each time. (S)
- **Text entry.** One character at a time from a line of about 95 (Settings) with a stop at each end. Let the
  list wrap around, and group it: abc / ABC / 123 / symbols. Show `=`, `<` and `^` as "Save",
  "Delete" and "Cancel": nothing on the page explains them. (M)

## 4. Always knowing where you are

- **(done 2026-12-20) A title on each page.** Filter, ADSR, Playmodes and Macro Osc do not say which voice they
  change. "Voice 1 > Filter" on the first line, or at the right of the last free line. The Voice
  page itself is full (13 rows), so there it needs the top bar or a smaller gap. (S-M)
- **(done 2026-12-20, without the preset's name) The play screen** has room on its label line: show the slot's sound name with a short mode
  ("kick_01  Single"), as the Macro Osc already shows its model. The loaded preset's name
  would also help. (S)
- **One numbering.** Voices are 0 and 1, slots are #1 and #2, CVs start at 1, so CV 1 drives V0
  and slot #2 is Voice 1. Use 1 and 2 everywhere on the screen (the numbers stored in presets
  need not change). Also update the readme and web page. (S, but touches many texts)
- **Clearer names:**

  | Now | Suggested | Reason |
  |---|---|---|
  | Sample (main menu) | Get or Freesound | it searches and downloads; sounds are chosen in Slot |
  | Playmodes | Play Mode | one mode, with its start and loop |
  | EXTIN Active | Active | the page is already External In |
  | Delay Active, Delay Time... | Active, Time... | the same |
  | V0 F. Base | V1 Flt Base | readable without the manual |
  | Api Key, rtrn | API Key, return | spelling |

- **Gray out what has no effect:** Playback Speed and Play Mode for a Macro Osc voice, the
  Macro Osc rows for a sample voice, Start and Loop in Slice mode, Threshold when recording starts
  by a press. Check each one in the audio code first. (M)

## 5. CV Matrix

- **Choose in two steps:** first the group (Voice 1, Voice 2, Macro Osc, Delay), then the
  parameter. It is one list of 48 now, and a new one always lands at the end. (M)
- **Apply the destination on the press, not while turning.** Each destination passed is sent to
  the audio, so scrolling through the list moves pitch, volume and filter for a moment. (S)
- **Show the CV live:** a small bar per row, also useful for finding the right cable. (M)
- **Negative amounts** (-100 to +100 %): inverted CV is missing. Old presets would load the same.
  This is a change in the audio too. (M)
- **Taken destinations are skipped without a word** (each can be used once). Show them gray, or
  allow two CVs on one destination. (S / L)
- Rows 1 and 2 are fixed to pitch and are changed by Pitch CV on the Voice page: show them gray,
  with "set in Voice". (S)

## 6. Sounds and slots

- **Choose from a list, not one file per page.** Slot shows name, description, tags, user, URL
  and license of one sound at a time; with 22 sounds that is up to 11 turns without seeing
  what comes next. Rec > Edit already has a good list: use it here, with the details on a
  second page. (M)
- **Listen before choosing:** play the highlighted sound on the slot's voice, and go back to the
  old one on a long press. The current sound would stop for it. (L)
- **Say what is empty:** a sound's page prints "Description:" and "Tags:" with nothing
  after them; leave those lines out. (S)
- **Sample > User** says "Go http://ctag-modular". Print the module's number address
  as About does, since names like that do not resolve on every network. (S)

## 7. Setup

- **First start without WiFi:** the network name and password must be dialled in letter by letter,
  and the web page cannot help because it needs WiFi. Options: pick the network from a scan (M), or a
  temporary access point with a setup page (L). The scan removes half the typing.
- **Show the connection** in the top bar (a small mark); it is only in More > About today. (S)
- **The web address** would be easy to reach from a QR code in More > About. (M)

## 8. Web page

- **Do more with your sounds:** the table can only download. Add "Slot 1", "Slot 2", Rename and
  Delete per row, and the same slot buttons after an upload or a Freesound download, in place of
  "assign it on the module". Needs new calls in the module; slot changes must go through
  the UI task, as the API key does. (M-L)
- **Listen in the browser:** a player per row for your sounds (the WAV link exists), and Freesound's
  previews in the results. The first loads the module's card while it plays: measure it. (S-M)
- **Order by use:** Your sounds, Upload, Freesound, then a closed "Setup" section with the API key
  and boot logo. (S)
- **Upload:** show the name, progress and result together, hide the progress bar until it is
  needed, and show MB, not bytes. (S)
- **Dark mode** and wider touch targets for phones: styles only. (S)
- **A status line** at the top: firmware version, card space, network. (M)

## What works well and should stay

- One encoder and one rule: turn, press, long press back.
- Cyan for the cursor and red for a selected value, on every page.
- The live waveforms and playheads on the play screen.
- Rec > Edit: the wave view with its line of hints ("Turn: cursor  Press: actions"). The
  other pages could borrow that line.
- Calibrate CV: it says what it needs before it starts.

## Suggested order

1. **Fixes:** 1.1, 1.2, 1.3, with simulator checks for each.
2. **Quick wins:** voice titles, sound names on the play screen, messages for failures, names.
3. **Safety and speed:** confirmations, the unsaved mark, encoder acceleration.
4. **CV Matrix:** apply on press, two-step choice, live CV; then negative amounts.
5. **Sounds:** the list in Slot, then the web page's slot buttons.
6. **Setup:** the network scan.

Steps 1 and 2 could go in the next release. Encoder acceleration should be tried by hand on the
module before it is released, as the simulator cannot show how it feels.
