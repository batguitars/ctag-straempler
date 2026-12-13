#!/usr/bin/env python3
"""End-to-end test of the firmware in the desktop simulator, for CI (no module needed).

Builds a card from ci-card/ (two CC0 sounds from freesound: 578526, a 48 kHz stereo snare,
and 610124, a 44.1 kHz mono snare), runs the simulator headless through the test harness
and checks:

  - a slot whose RAW file is missing boots and plays silence (no abort, no files deleted)
  - a RAW decoded before sample rate conversion existed plays slow (48 kHz data at 44.1 kHz)
    and is decoded again, converted, when chosen in the slot browser; only once
  - converted and unconverted RAW files have exactly the expected length
  - a slot file taken away is played as silence and comes back when chosen again
  - no AddressSanitizer, LeakSanitizer or UndefinedBehaviorSanitizer report (outside the
    helix MP3 decoder, whose UBSan reports are known: see PROGRESS.md)

  ci_test.py [--sim-binary sim/build/straempler-sim] [--out ci-out]
"""
import argparse
import json
import math
import os
import shutil
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import th          # noqa: E402
import compare     # noqa: E402

OUT_RATE = 44100
SLOT1 = "fwd:1 long idle press idle press wait:800"            # main -> slot 1's Freesound browser
SLOT2 = "fwd:1 long idle fwd:1 idle press idle press wait:800"  # main -> slot 2's Freesound browser
LEAVE = "long idle"                                             # leave the Slot menu (assigns the files)

failures = []


def check(cond, what):
    print(("ok    " if cond else "FAIL  ") + what, flush=True)
    if not cond:
        failures.append(what)


def mp3_frames(path):
    """(frames, samples per frame, sample rate) of an MPEG audio file"""
    br = {1: [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320],
          2: [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160]}
    rates = {3: [44100, 48000, 32000], 2: [22050, 24000, 16000], 0: [11025, 12000, 8000]}
    b = open(path, "rb").read()
    p = 0
    if b[:3] == b"ID3":
        p = 10 + ((b[6] & 0x7f) << 21 | (b[7] & 0x7f) << 14 | (b[8] & 0x7f) << 7 | (b[9] & 0x7f))
    n = rate = spf = 0
    while p + 4 <= len(b):
        if b[p] != 0xff or (b[p + 1] & 0xe0) != 0xe0:
            p += 1
            continue
        ver, layer = (b[p + 1] >> 3) & 3, (b[p + 1] >> 1) & 3
        bi, ri, pad = b[p + 2] >> 4, (b[p + 2] >> 2) & 3, (b[p + 2] >> 1) & 1
        if ver == 1 or layer != 1 or bi in (0, 15) or ri == 3:
            p += 1
            continue
        rate, spf = rates[ver][ri], (1152 if ver == 3 else 576)
        n += 1
        p += (144 if ver == 3 else 72) * br[1 if ver == 3 else 2][bi] * 1000 // rate + pad
    return n, spf, rate


def expected_raw_frames(mp3):
    """the frames a decode writes: all decoded frames, converted to OUT_RATE if needed"""
    n, spf, rate = mp3_frames(mp3)
    frames = n * spf
    return frames if rate == OUT_RATE else (frames - 1) * OUT_RATE // rate + 1


class Run:
    """one simulator session on the card image: command lines, log, sanitizer check"""

    def __init__(self, sim, img, name, lines):
        self.log, self.results = [], []
        t = th.open_target(sim_binary=sim, sim_args=["--sd", img], timeout=60)
        self.log_line = lambda line, log=False: self.log.append(line)
        counter = [0]
        ok = True
        for cmd in lines:
            r = th.run_line(t, cmd, counter, timeout=60, save=False, on_line=self.log_line)
            self.results.append(r)
            if not r.ok:
                ok = False
                break
        t.p.stdin.close()
        self.log += t.p.stdout.read().splitlines()   # what it says on its way out (LeakSanitizer)
        code = t.p.wait(timeout=30)
        check(ok, f"{name}: all commands answered ({'; '.join(r.cmd for r in self.results if not r.ok) or 'none failed'})")
        check(code == 0, f"{name}: the simulator exits cleanly (code {code})")
        bad = [line for line in self.log
               if ("Sanitizer" in line or "runtime error" in line) and "/helix/" not in line]
        check(not bad, f"{name}: no sanitizer reports" + (f": {bad[0]}" if bad else ""))
        with open(os.path.join(OUT, name + ".log"), "w") as f:
            f.write("\n".join(self.log) + "\n")

    def logged(self, text):
        return any(text in line for line in self.log)

    def audio(self):
        """the recordings' rows, in order"""
        return [a[2] for r in self.results for a in r.audio]

    def states(self):
        return [s for r in self.results for s in r.states]


def sounds(rows):
    return any(row[3] > 0 for row in rows)


def pitch(rows):
    """median zero-crossing pitch of the louder windows"""
    hz = sorted(row[4] for row in rows if row[1] > 500)
    return hz[len(hz) // 2] if hz else 0


def export(sim, img, name):
    d = os.path.join(OUT, name)
    shutil.rmtree(d, ignore_errors=True)
    subprocess.run([sim, "--headless", "--mute", "--sd", img, "--export", d],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120, check=True)
    return d


def find(d, rel):
    """a file in an exported card, whatever the case of its name"""
    path = d
    for part in rel.split("/"):
        names = {n.upper(): n for n in os.listdir(path)} if os.path.isdir(path) else {}
        if part.upper() not in names:
            return None
        path = os.path.join(path, names[part.upper()])
    return path


def raw_frames(d, sid):
    p = find(d, f"RAW/{sid}.RAW")
    return os.path.getsize(p) // 4 if p else -1


def raw_rate(d, sid):
    p = find(d, f"POOL/{sid}.JSN")
    return json.load(open(p)).get("raw_rate") if p else None


def main():
    global OUT
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sim-binary", default=os.path.join(HERE, "..", "..", "sim", "build", "straempler-sim"))
    ap.add_argument("--out", default="ci-out", help="output directory: logs, card images (default ci-out)")
    a = ap.parse_args()
    OUT, sim = a.out, os.path.abspath(a.sim_binary)
    os.makedirs(OUT, exist_ok=True)

    # the card: ci-card/, plus a RAW of 578526 as decoded before conversion existed: 48 kHz
    # data (a 1 kHz sine at 48 kHz, which plays at 918.75 Hz), its JSN without "raw_rate".
    # 610124 has no RAW: its slot must play silence.
    card = os.path.join(OUT, "card")
    shutil.rmtree(card, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "ci-card"), card, ignore=shutil.ignore_patterns("README.md"))
    os.makedirs(os.path.join(card, "RAW"))
    n_old = mp3_frames(os.path.join(card, "POOL", "578526.MP3"))[0] * 1152
    with open(os.path.join(card, "RAW", "578526.RAW"), "wb") as f:
        f.write(b"".join(struct.pack("<hh", v, v) for v in
                         (int(8000 * math.sin(2 * math.pi * 1000 * i / 48000)) for i in range(n_old))))
    img = os.path.join(OUT, "card.img")
    compare.make_card(sim, card, img)
    want48 = expected_raw_frames(os.path.join(card, "POOL", "578526.MP3"))
    want44 = expected_raw_frames(os.path.join(card, "POOL", "610124.MP3"))
    print(f"expected RAW frames: 578526 {want48} (from {n_old} at 48 kHz), 610124 {want44}")

    print("== 1: boot with an old RAW and a missing RAW")
    r = Run(sim, img, "1-boot", ["wait:2500 idle state",
                                 "rec:800 gate:1=400 audio", "rec:800 gate:2=400 audio"])
    check(r.logged("Voice 1 cannot play /RAW/610124.RAW"), "missing RAW: logged, voice 1 plays silence")
    s = r.states()
    check(bool(s) and s[0]["slots"][1]["name"] == "610124", "missing RAW: slot 2 still names 610124")
    rec = r.audio()
    check(len(rec) == 2 and sounds(rec[0]) and abs(pitch(rec[0]) - 919) < 40,
          f"old RAW plays slow: 1 kHz at 48 kHz sounds at {pitch(rec[0]) if rec else '?'} Hz (918.75 expected)")
    check(len(rec) == 2 and not sounds(rec[1]), "missing RAW: slot 2 is silent")

    print("== 2: choose 578526 for slot 1 again: decoded again, converted")
    r = Run(sim, img, "2-redecode", ["wait:2500 idle", SLOT1 + " press wait:4000", LEAVE,
                                     "rec:800 gate:1=400 audio"])
    check(r.logged("578526 is 48000 Hz and was decoded without conversion: decoding again"), "old RAW detected")
    check(r.logged("Voice 0 lets go of /RAW/578526.RAW"), "voice 0 lets go of the file first")
    check(r.logged("Converting 48000 Hz to 44100 Hz"), "converted from 48 kHz")
    check(r.audio() and sounds(r.audio()[0]), "slot 1 plays the new RAW")
    d = export(sim, img, "card-2")
    check(raw_frames(d, "578526") == want48, f"578526.RAW has {raw_frames(d, '578526')} frames ({want48} expected)")
    check(raw_rate(d, "578526") == OUT_RATE, "578526.JSN is marked raw_rate 44100")

    print("== 3: choose it again: not decoded again; slot 2: 610124 (44.1 kHz mono, RAW missing)")
    r = Run(sim, img, "3a-again", ["wait:2500 idle", SLOT1 + " press wait:2000", LEAVE, "state"])
    check(not r.logged("Decode MP3"), "578526 is not decoded again")
    s = r.states()
    check(bool(s) and s[0]["slots"][0]["name"] == "578526", "slot 1 still names 578526")
    r = Run(sim, img, "3b-slot2", ["wait:2500 idle", SLOT2 + " press wait:4000", LEAVE,
                                   "rec:800 gate:2=400 audio"])
    check(r.logged("Decode MP3"), "610124 is decoded (its RAW is missing)")
    check(not r.logged("Converting"), "44.1 kHz is not converted")
    check(r.audio() and sounds(r.audio()[0]), "slot 2 plays 610124 now")
    d = export(sim, img, "card-3")
    check(raw_frames(d, "610124") == want44, f"610124.RAW has {raw_frames(d, '610124')} frames ({want44} expected)")
    check(raw_frames(d, "578526") == want48, "578526.RAW unchanged")

    print("== 4: take slot 1's RAW away, boot, choose the sound again")
    Run(sim, img, "4a-mv", ["wait:2500 idle mv:/RAW/578526.RAW=/RAW/578526.OLD"])
    r = Run(sim, img, "4b-missing", ["wait:2500 idle", "rec:800 gate:1=400 audio",
                                     SLOT1 + " press wait:4000", LEAVE, "rec:800 gate:1=400 audio"])
    check(r.logged("Voice 0 cannot play /RAW/578526.RAW"), "missing RAW: logged, voice 0 plays silence")
    rec = r.audio()
    check(len(rec) == 2 and not sounds(rec[0]), "slot 1 is silent without its RAW")
    check(r.logged("Decode MP3"), "choosing it decodes it again")
    check(len(rec) == 2 and sounds(rec[1]), "slot 1 plays again")
    d = export(sim, img, "card-4")
    check(find(d, "POOL/578526.MP3") is not None and find(d, "POOL/578526.JSN") is not None,
          "the sound's MP3 and JSN are still on the card")
    check(raw_frames(d, "578526") == want48, "578526.RAW decoded again with the expected length")

    print(f"\n{len(failures)} check(s) failed" if failures else "\nall checks passed")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
