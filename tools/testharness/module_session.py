#!/usr/bin/env python3
"""The on-module checks of PROGRESS.md's to-do list, one step at a time.

Each step runs on its own, prints what it measured and a verdict, and adds its results to
OUT/results.json (with the firmware's log lines in OUT/log.txt, secrets filtered out), so
a session can go step by step with plugging in between. Needs a test build on the module
(components/testharness). The simulator (--sim) runs the same steps, for trying them.

Steps:
  check                 harness, WiFi, heap, uptime
  input LABEL           the codec input as it arrives, per channel (inlevel:2000), e.g.
                        "input unplugged", "input both", "input left", "input right"
  codec                 the input with codec register writes: right line in set on its
                        own (0x0217), both at +12 dB, then the start-up values again
  i2s                   with both outputs patched into the inputs (L out -> L in, R out ->
                        R in): a test tone (440 Hz left, 1000 Hz right) through all 16
                        settings of the four I2S format bits in which ESP-IDF v5.5 and v4.1
                        differ; says which arrive on the right side, clean (put back after)
  i2s rx                with a signal in the inputs: the 4 receive settings
  monitor               Rec > Monitor on with Source Input (the settings are put back):
                        the output's level against the input's; Monitor off: silence
  web                   1 MB upload and WAV download over WiFi (timed, checked byte for
                        byte); an upload with slice markers and their cue points in the
                        WAV download
  freesound QUERY       a Freesound search and the first result's download (timed)
  kit                   two uploaded tones made into a kit on the module, checked
  sdread [SECONDS]      the card's sustained reads (plan for a wider Pitch CV range, step
                        0): two readers in 8, 16, 32 KB blocks into internal RAM and PSRAM,
                        one reader in 8 KB, SECONDS each (default 10); the speed both voices
                        could keep up with, per block size. Voices idle
  tape LABEL [SECONDS]  can the card carry a tape beside the voices (the tape's step 0): the patch
                        as it is, both voices struck in turn: nothing, 2 and 4 tracks with
                        a take, the task on core 1 below the audio task; then nothing and
                        4 again while the web page is loaded over and over
                        (needs --host); SECONDS each (default 60). LABEL names the patch
  clean                 deletes the files these steps made (SESSION_*, their kits)

  module_session.py --port /dev/ttyUSB0 --host <module address> input unplugged
"""
import argparse
import json
import math
import os
import re
import struct
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import th  # noqa: E402

SECRETS = re.compile(r"ssid|passw|apikey|piggies|token|bssid", re.I)


class Session:
    def __init__(self, args):
        self.args = args
        os.makedirs(args.out, exist_ok=True)
        self.results_path = os.path.join(args.out, "results.json")
        self.log = open(os.path.join(args.out, "log.txt"), "a")
        sim_args = []
        if args.sim:
            sim_args = ["--headless", "--mute", "--http-port", str(args.http_port)]
            if args.sd:
                sim_args += ["--sd", args.sd]
            if args.audio_in:
                sim_args += ["--audio-in", args.audio_in]
            if args.loopback:
                sim_args += ["--loopback"]
        self.t = th.open_target(port=args.port, sim_binary=args.sim_binary, sim_args=sim_args)
        self.counter = [0]
        self.host = f"127.0.0.1:{args.http_port}" if args.sim else args.host

    def close(self):
        self.t.close()
        self.log.close()

    def _log(self, line, log=False):
        if log and not SECRETS.search(line):
            self.log.write(line + "\n")

    def do(self, cmd, timeout=60, quiet=False):
        r = th.run_line(self.t, cmd, self.counter, timeout=timeout, save=False, on_line=self._log)
        for rep in [] if quiet else r.replies:
            if rep.startswith("err") or rep.startswith("timeout"):
                print(f"  ! {cmd}: {rep}")
        return r

    def state(self):
        r = self.do("state")
        return r.states[-1] if r.states else {}

    def load(self, step):
        """the latest saved results of step ({} if none), without their step and time"""
        allr = json.load(open(self.results_path)) if os.path.exists(self.results_path) else []
        last = next((x for x in reversed(allr) if x.get("step") == step), {})
        return {k: v for k, v in last.items() if k not in ("step", "time")}

    def save(self, step, data):
        allr = json.load(open(self.results_path)) if os.path.exists(self.results_path) else []
        allr.append({"step": step, "time": time.strftime("%Y-%m-%d %H:%M:%S"), **data})
        with open(self.results_path, "w") as f:
            json.dump(allr, f, indent=1)

    # ---- web
    def url(self, path):
        if not self.host:
            sys.exit("the web steps need --host (the module's address)")
        return f"http://{self.host}{path}"

    def http(self, method, path, body=None, headers=None, timeout=120):
        req = urllib.request.Request(self.url(path), data=body, method=method, headers=headers or {})
        t0 = time.time()
        try:
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                data = resp.read()
                return resp.status, data, time.time() - t0
        except urllib.error.HTTPError as e:
            return e.code, e.read(), time.time() - t0


# ---- helpers

def inlevel(s, ms=2000):
    r = s.do(f"inlevel:{ms}")
    out = {}
    for rep in r.replies:
        m = re.match(r"inlevel ([LR]) n=(\d+) peak=(\S+) rms=(\S+) dc=(\S+) zeros=(\d+) lowbits=(\S+)"
                     r" hz=(\S+) crest=(\S+)", rep)
        if m:
            out[m.group(1)] = {"n": int(m.group(2)), "peak_db": float(m.group(3)), "rms_db": float(m.group(4)),
                               "dc_db": float(m.group(5)), "zeros": int(m.group(6)), "lowbits": m.group(7),
                               "hz": float(m.group(8)), "crest": float(m.group(9))}
    return out


def channel_verdict(c):
    if not c:
        return "no reply"
    if c["zeros"] == c["n"]:
        return "exactly 0: no data reaches the ESP32 on this slot"
    if c["peak_db"] < -60:
        return f"noise only (peak {c['peak_db']:.1f} dBFS)"
    return (f"signal: peak {c['peak_db']:.1f} dBFS, RMS {c['rms_db']:.1f} dBFS, {c['hz']:.0f} Hz, "
            f"crest {c['crest']:.1f} dB (3.0: a clean sine)")


def print_levels(lv, label):
    print(f"  {label}:")
    for ch in "LR":
        c = lv.get(ch)
        extra = f"  (DC {c['dc_db']:.1f} dBFS, zero words {c['zeros']} of {c['n']})" if c else ""
        print(f"    {ch}: {channel_verdict(c)}{extra}")


def tone_raw(hz, secs, amp=8000):
    return b"".join(struct.pack("<hh", v, v) for v in
                    (int(amp * math.sin(2 * math.pi * hz * i / 44100)) for i in range(int(44100 * secs))))


def wav_parts(b):
    """{chunk id: bytes} of a WAV, and whether its sizes add up"""
    out, p = {}, 12
    while p + 8 <= len(b):
        cid, ln = b[p:p + 4], struct.unpack("<I", b[p + 4:p + 8])[0]
        out[cid] = b[p + 8:p + 8 + ln]
        p += 8 + ln + (ln & 1)
    return out, len(b) >= 12 and struct.unpack("<I", b[4:8])[0] == len(b) - 8 and p == len(b)


def browse_to(s, nav, name):
    """runs nav, then turns the encoder until the browser shows name"""
    r = s.do(nav + " state")
    for _ in range(80):
        br = (r.states[-1].get("browser") if r.states else None) or {}
        if br.get("name") == name:
            return True
        if not br:
            return False
        r = s.do("fwd:1 wait:300 state")
    return False


# ---- steps

def step_check(s, args):
    st = s.state()
    info = st.get("info", {})
    ok = bool(st)
    print(f"  harness: {'answers' if ok else 'NO ANSWER'}; menu {st.get('menu_name')}; WiFi "
          f"{'connected' if st.get('wifi') else 'not connected'}")
    print(f"  uptime {info.get('uptime_ms', 0) / 1000:.0f} s, heap free {info.get('heap_free')} "
          f"(lowest {info.get('heap_min_free')})")
    if s.host:
        code, body, secs = s.http("GET", "/")
        print(f"  web page: {code}, {len(body)} bytes in {secs:.2f} s")
    s.save("check", {"state_ok": ok, "wifi": st.get("wifi"), "info": info})


def step_input(s, args):
    label = args.arg or "input"
    lv = inlevel(s)
    print_levels(lv, label)
    s.save("input", {"label": label, "levels": lv})


CODEC_TRIES = [
    ("start-up values (left 0 dB, copied to right)", []),
    ("right line in written on its own, 0 dB (0x0217)", ["0217"]),
    ("both line ins at +12 dB (0x001F, 0x021F)", ["001F", "021F"]),
    ("start-up values again (0x0017, 0x0117)", ["0017", "0117"]),
]


def step_codec(s, args):
    res = []
    for label, words in CODEC_TRIES:
        for w in words:
            s.do(f"codec:{w}")
        lv = inlevel(s)
        print_levels(lv, label)
        res.append({"label": label, "words": words, "levels": lv})
    s.save("codec", {"tries": res})


def i2s_bits(s, setting=None):
    r = s.do("i2s" + (f":{setting}" if setting else ""))
    for rep in r.replies:
        m = re.match(r"i2s rx_msb_right=(\d) rx_msb_shift=(\d) tx_msb_right=(\d) tx_msb_shift=(\d)", rep)
        if m:
            return "".join(m.groups())
    return None


def clean(c, hz):
    """a channel that carries a clean sine of hz: within 3 %, crest about 3 dB, not quiet"""
    return bool(c) and c["peak_db"] > -60 and abs(c["hz"] - hz) <= 0.03 * hz and abs(c["crest"] - 3.0) <= 0.4


def step_i2s(s, args):
    start = i2s_bits(s)
    print(f"  the firmware starts with rx_msb_right rx_msb_shift tx_msb_right tx_msb_shift = {start}"
          " (ESP-IDF v4.1 had 0000)")
    res = []
    if args.arg == "rx":
        settings = [f"{a}{b}xx" for a in "10" for b in "10"]
    else:
        settings = [f"{a}{b}{c}{d}" for a in "10" for b in "10" for c in "10" for d in "10"]
        s.do("tone:440/1000")
    for setting in settings:
        got = i2s_bits(s, setting)
        lv = inlevel(s, 700)
        L, R = lv.get("L"), lv.get("R")
        if args.arg == "rx":
            verdict = " ".join(f"{ch}: {c['hz']:.0f} Hz crest {c['crest']:.1f} peak {c['peak_db']:.1f}"
                               for ch, c in (("L", L), ("R", R)) if c)
        elif clean(L, 440) and clean(R, 1000):
            verdict = "RIGHT: 440 Hz left, 1000 Hz right, both clean"
        elif clean(L, 1000) and clean(R, 440):
            verdict = "swapped: clean, but left and right change places"
        else:
            verdict = "wrong: " + ", ".join(
                f"{ch} {c['hz']:.0f} Hz crest {c['crest']:.1f} peak {c['peak_db']:.1f}" if c else f"{ch} none"
                for ch, c in (("L", L), ("R", R)))
        print(f"  {got}: {verdict}")
        res.append({"bits": got, "levels": lv, "verdict": verdict})
    s.do("tone:off")
    i2s_bits(s, start)
    right = [x["bits"] for x in res if x["verdict"].startswith("RIGHT")]
    if args.arg != "rx":
        print(f"  right: {', '.join(right) or 'none'}; put back to {start}")
    s.save("i2s", {"start": start, "mode": args.arg or "loopback", "tries": res, "right": right})


def step_monitor(s, args):
    """the Rec screen's rows: Record, Source, Start, Threshold, Format, Max length, Monitor, Edit"""
    s.do("tab:rec idle")
    toggles = []

    def listening():
        return s.state().get("recorder", {}).get("monitor") is True

    # (Monitor, Source) has four combinations; toggling Monitor, Source, Monitor visits all
    plan = [("monitor", "bwd:2 press fwd:1 press idle fwd:2"),
            ("source", "fwd:1 press fwd:1 press idle bwd:1"),
            ("monitor", "bwd:2 press fwd:1 press idle fwd:2")]
    on = listening()
    for name, cmd in plan:
        if on:
            break
        s.do(cmd)
        toggles.append((name, cmd))
        on = listening()
    if not on:
        print("  ! could not turn Monitor on with Source Input")
    lv = inlevel(s, 1000)
    r = s.do("rec:1000 audio")
    rows = r.audio[-1][2] if r.audio else []
    out_rms = [max((row[1] for row in rows), default=0), max((row[2] for row in rows), default=0)]
    # Monitor off: back the way we came
    for name, cmd in reversed(toggles):
        s.do(cmd)
    off_now = not listening()
    r2 = s.do("rec:500 audio")
    rows2 = r2.audio[-1][2] if r2.audio else []
    off_peak = max((row[3] for row in rows2), default=0)
    s.do("long idle")

    def db(v):
        return 20 * math.log10(v / 32768) if v > 0 else -999

    print(f"  Monitor on (Source Input): {'yes' if on else 'NO'}")
    print_levels(lv, "input")
    print(f"  output while monitoring: RMS L {db(out_rms[0]):.1f} dBFS, R {db(out_rms[1]):.1f} dBFS "
          "(with Monitor at unity, about the input's RMS)")
    print(f"  settings put back, monitoring {'off' if off_now else 'STILL ON'}; output then: peak "
          f"{db(off_peak):.1f} dBFS (silence expected with no slot playing)")
    print("  listen: with Monitor on you should have heard the input on the outputs")
    s.save("monitor", {"on": on, "input": lv, "out_rms": out_rms, "off": off_now, "off_peak": off_peak,
                       "toggles": [t[0] for t in toggles]})


def step_web(s, args):
    res = {}
    data = os.urandom(1024 * 1024 // 4 * 4)
    code, _, secs = s.http("PUT", "/drop_sample", data, {"Name": "SESSION_1MB"})
    res["upload"] = {"code": code, "secs": secs, "kb_s": len(data) / 1024 / secs}
    print(f"  upload 1 MB: {code}, {secs:.1f} s, {len(data) / 1024 / secs:.0f} KB/s")
    code, wav, secs = s.http("GET", "/api/sounds/wav?name=SESSION_1MB")
    parts, ok = wav_parts(wav)
    same = parts.get(b"data") == data
    res["download"] = {"code": code, "secs": secs, "kb_s": len(wav) / 1024 / secs, "same": same and ok}
    print(f"  WAV download: {code}, {secs:.1f} s, {len(wav) / 1024 / secs:.0f} KB/s, "
          f"{'the same bytes' if same and ok else 'DIFFERENT'}")
    tone = tone_raw(440, 1.0)
    code, _, _ = s.http("PUT", "/drop_sample", tone, {"Name": "SESSION_cues", "Slices": "11025,22050,33075"})
    code2, wav, _ = s.http("GET", "/api/sounds/wav?name=SESSION_cues")
    parts, ok = wav_parts(wav)
    cue = parts.get(b"cue ", b"")
    pts = [struct.unpack("<II4sIII", cue[4 + 24 * i:28 + 24 * i])[5]
           for i in range(struct.unpack("<I", cue[:4])[0])] if len(cue) >= 4 else []
    res["cues"] = {"codes": [code, code2], "cues": pts, "ok": pts == [11025, 22050, 33075] and ok}
    print(f"  upload with markers, WAV download: {code}/{code2}, cue points {pts} "
          f"({'right' if res['cues']['ok'] else 'WRONG'})")
    s.save("web", res)


def step_freesound(s, args):
    q = args.arg or "piano"
    code, body, secs = s.http("GET", "/api/freesound/search?" + urllib.parse.urlencode({"q": q}))
    try:
        found = json.loads(body)
    except ValueError:
        found = {}
    results = found.get("results") if isinstance(found, dict) else found
    results = results or []
    print(f"  search '{q}': {code}, {len(results)} results in {secs:.1f} s")
    if not results:
        s.save("freesound", {"search_code": code, "results": 0})
        return
    sid = results[0].get("id")
    t0 = time.time()
    code, _, _ = s.http("POST", f"/api/freesound/download?id={sid}")
    st = {}
    while time.time() - t0 < 300:
        _, body, _ = s.http("GET", "/api/freesound/status")
        st = json.loads(body)
        if st.get("state") in ("done", "failed"):
            break
        time.sleep(0.5)
    secs = time.time() - t0
    print(f"  download of {sid} ({results[0].get('name', '')}): {st.get('state')} in {secs:.1f} s "
          f"{st.get('message', '')}")
    s.save("freesound", {"query": q, "id": sid, "state": st.get("state"), "secs": secs})


def step_kit(s, args):
    a, b = tone_raw(330, 0.3), tone_raw(660, 0.4)
    codes = [s.http("PUT", "/drop_sample", a, {"Name": "SESSION_ka"})[0],
             s.http("PUT", "/drop_sample", b, {"Name": "SESSION_kb"})[0]]
    ok = browse_to(s, "tab:rec bwd:1 press idle", "+ Make a kit")
    s.do("press idle")
    added = []
    for n in ("SESSION_ka", "SESSION_kb"):
        added.append(browse_to(s, "idle", n))
        s.do("press idle")
    made = browse_to(s, "idle", "= Make the kit (2 sounds)")
    r = s.do("press wait:2000 idle state", timeout=120)
    w = (r.states[-1].get("wave") or {}) if r.states else {}
    kit = w.get("name", "")
    code, wav, _ = s.http("GET", f"/api/sounds/wav?name={kit}") if kit else (0, b"", 0)
    parts, wok = wav_parts(wav)
    same = parts.get(b"data") == a + b
    good = codes == [200, 200] and ok and all(added) and made and same and w.get("slices") == [len(a) // 4]
    print(f"  kit {kit or '?'}: slices {w.get('slices')}, {'the two sounds joined' if same else 'NOT the sounds'}"
          f" ({'right' if good else 'WRONG'})")
    s.do("long idle long idle long idle")
    if kit:
        with open(os.path.join(s.args.out, "kits.txt"), "a") as f:
            f.write(kit + "\n")
    s.save("kit", {"kit": kit, "slices": w.get("slices"), "ok": good})


def cvstat(s, ms=2000):
    r = s.do(f"cvstat:{ms}")
    out = {}
    for rep in r.replies:
        m = re.match(r"cvstat (\d) n=(\d+) mean=(\S+) sd=(\S+) min=(\d+) max=(\d+) volts=(\S+)", rep)
        if m:
            out[int(m.group(1))] = {"n": int(m.group(2)), "mean": float(m.group(3)), "sd": float(m.group(4)),
                                    "min": int(m.group(5)), "max": int(m.group(6)), "volts": float(m.group(7))}
    return out


CV_STEADY_SD = 6.0          # menu_cvcal.c STEADY_SD: an input noisier than this is refused


def step_cv(s, args):
    """the CV inputs' readings over 2 s: "cv unplugged" (all four), or "cv c1" / "cv c3" with that
    note held on CV 1; after c1 and c3, what they say about CV 1's scale and 0 V"""
    label = args.arg or "unplugged"
    st = cvstat(s)
    for ch, c in sorted(st.items()):
        print(f"  CV {ch}: mean {c['mean']:.2f} (min {c['min']}, max {c['max']}), SD {c['sd']:.2f} counts"
              f" {'(steady)' if c['sd'] <= CV_STEADY_SD else '(NOT steady for the menu)'}, {c['volts']:+.4f} V now")
    res = s.load("cv")
    res[label] = st
    s.save("cv", res)
    c1, c3 = res.get("c1", {}).get("1") or res.get("c1", {}).get(1), res.get("c3", {}).get("1") or res.get("c3", {}).get(1)
    if c1 and c3:
        cpv = (c3["mean"] - c1["mean"]) / 2
        zero = c1["mean"] - cpv
        print(f"  CV 1 from C1 and C3: {cpv:.2f} counts/V ({(cpv / 588 - 1) * 100:+.2f} % from the default 588), "
              f"0 V at {zero:.1f} (default 836: {(zero - 836) / cpv * 1000:+.0f} mV)")
        # uncalibrated, a real volt reads as cpv/588 volts: an octave plays that much of 1200 cents
        print(f"  uncalibrated, an octave plays {(cpv / 588 - 1) * 1200:+.1f} cents off"
              f" ({cpv / 588 * 1200:.1f} cents a volt; - narrow, + wide)")
        un = res.get("unplugged", {}).get("1") or res.get("unplugged", {}).get(1)
        if un:
            print(f"  unplugged CV 1 read {un['mean']:.1f}: {(un['mean'] - zero) / cpv * 1200:+.1f} cents from that line")


def step_voct(s, args):
    """"voct setup": a 220 Hz tone (VOCT_TONE, 20 s) in slot 1, Voice 0's Pitch CV on V/oct; then
    "voct NAME" with a note held on CV 1: the gate held, what plays (Hz), and its distance in
    cents from the earlier notes"""
    if args.arg == "setup":
        tone = os.path.join(s.args.out, "VOCT_TONE.RAW")
        with open(tone, "wb") as f:
            f.write(tone_raw(220, 20, 10000))
        s.do("rm:/USR/VOCT_TONE.RAW")      # a copy cut short earlier
        if s.host:     # over WiFi: seconds; over the serial link 3.5 MB takes 7 minutes or more
            code, _, secs = s.http("PUT", "/drop_sample", open(tone, "rb").read(), {"Name": "VOCT_TONE"},
                                   timeout=300)
            print(f"  VOCT_TONE over the web: HTTP {code} in {secs:.1f} s")
        else:
            s.do(f"put:/USR/VOCT_TONE.RAW={tone}", timeout=1200)
        # Voice 1 > Source > Sound opens on the kind the voice has: My sounds may be the other one
        s.do("tab:play idle press idle fwd:9 press idle press bwd:9 press idle fwd:1 press idle")
        ok = False
        for turn in ("", "fwd:1 "):
            r = s.do(f"{turn}press wait:800 state")
            if (r.states[-1].get("menu_name") if r.states else None) == "slot_user":
                ok = browse_to(s, "wait:50", "VOCT_TONE")
                break
            s.do("long idle press idle")
        if ok:
            s.do("press wait:1000 long idle long idle")
        # Pitch CV two steps up from wherever it is: V/oct (it stops there)
        s.do("tab:play idle press idle fwd:3 press fwd:2 press idle long idle long idle long idle")
        v0 = (s.state().get("voices") or [{}])[0]
        print(f"  VOCT_TONE in slot 1: {'yes' if ok else 'NOT FOUND'}; Pitch CV on: "
              f"{'yes' if v0.get('speed') is not None else 'NO'} (speed {v0.get('speed')})")
        s.save("voct-setup", {"slot": ok, "speed": v0.get("speed")})
        return
    name = args.arg or "note"
    r = s.do("gate:1=on wait:300 rec:2000 freq gate:1=off state")
    f = [x for x in r.replies if x.startswith("freq ")]
    hz = float(f[0].split()[1][2:]) if f else 0.0
    gl = re.search(r"glitches=(\d+)/(\d+)", f[0]) if f else None
    v0 = (r.states[-1]["voices"][0] if r.states else {})
    res = s.load("voct")
    res[name] = {"hz": hz, "pitch_cv_volts": v0.get("pitch_cv_volts"), "speed": v0.get("speed"),
                 "glitches": int(gl.group(1)) if gl else None}
    s.save("voct", res)
    print(f"  {name}: {hz:.3f} Hz (speed {v0.get('speed')}, CV 1 {v0.get('pitch_cv_volts')} V; "
          f"discontinuities in 1.9 s: {gl.group(1) if gl else '?'})")
    for other, o in res.items():
        if other != name and o.get("hz") and hz:
            c = 1200 * math.log2(hz / o["hz"])
            print(f"    from {other}: {c:+.1f} cents ({c / 1200:+.3f} octaves; nearest whole: {c - 1200 * round(c / 1200):+.1f} cents off)")


SDREAD_RUNS = [(8, 2, ""), (16, 2, ""), (32, 2, ""), (8, 2, "p"), (16, 2, "p"), (32, 2, "p"), (8, 1, "")]
SDREAD_MARGIN = 0.7      # a voice may use 70 % of what its reader sustains
VOICE_BYTES_S = 44100 * 4


def step_sdread(s, args):
    """the card's sustained reads: rate, slowest read, reads too slow for speed 4/8; with
    two readers, the highest speed each voice could keep (70 % of its share)"""
    secs = int(args.arg or 10)
    rows = []
    for kb, n, mem in SDREAD_RUNS:
        r = s.do(f"sdread:{secs}={kb}/{n}{mem}", timeout=secs + 60)
        rep = [x for x in r.replies if x.startswith("sdread ") or x.startswith("err sdread")]
        if not rep or rep[0].startswith("err"):
            print(f"  {kb} KB, {n} reader(s), {'PSRAM' if mem else 'internal'}: {rep[0] if rep else 'no reply'}")
            rows.append({"kb": kb, "n": n, "mem": "psram" if mem else "int", "error": rep[0] if rep else "no reply"})
            continue
        f = dict(kv.split("=", 1) for kv in rep[0].split()[1:])
        row = {"kb": kb, "n": n, "mem": f["mem"], "rate": int(f["rate"]), "rmax_ms": float(f["rmax_ms"]),
               "ravg_ms": float(f["ravg_ms"]), "over_4x": int(f["over_4x"]), "over_8x": int(f["over_8x"]),
               "reads": int(f["reads"]), "files": f["files"]}
        # each voice's share of the rate, with the margin: the speed it could keep up with
        row["speed_per_voice"] = round(row["rate"] / n * SDREAD_MARGIN / VOICE_BYTES_S, 2)
        rows.append(row)
        ok = [sp for sp, over in ((4, row["over_4x"]), (8, row["over_8x"]))
              if over == 0 and row["speed_per_voice"] >= sp]
        print(f"  {kb:2d} KB, {n} reader(s), {'PSRAM   ' if mem else 'internal'}: {row['rate'] / 1e6:.2f} MB/s, "
              f"reads avg {row['ravg_ms']:.1f} ms, slowest {row['rmax_ms']:.1f} ms; too slow for speed 4: "
              f"{row['over_4x']}, for 8: {row['over_8x']} of {row['reads']}; per voice up to speed "
              f"{row['speed_per_voice']} -> {'speed ' + str(max(ok)) + ' OK' if ok else 'neither 4 nor 8'}")
    s.save("sdread", {"seconds": secs, "margin": SDREAD_MARGIN, "runs": rows})


TAPE_LOW_MS = 1000       # the read-ahead must not fall below this (3 s is all of it)
TAPE_RUNS = None         # (a script's own choice of runs)


def step_tape(s, args):
    """a tape beside the voices: read-ahead, the audio task's time, what the voices notice"""
    label, _, secs = (args.arg or "patch").partition(" ")
    secs = int(secs or 60)
    rows = []
    for what, web in TAPE_RUNS or [("0t", 0), ("2wtc1p20", 0), ("4wtc1p20", 0)] + ([("0t", 1), ("4wtc1p20", 1)] if s.host else []):
        over, times = threading.Event(), []

        def load_page():
            while not over.is_set():
                try:
                    times.append(s.http("GET", "/", timeout=20)[2])
                except OSError:
                    times.append(20.0)
        page = threading.Thread(target=load_page)
        if web:
            page.start()
        try:
            t0 = time.time()
            r = s.do(f"tapebench:{secs}={what}", timeout=secs + 400)
            took = time.time() - t0
        finally:
            over.set()
            if web:
                page.join()
        f, bt = {}, {}
        for rep in r.replies:
            if rep.startswith(("tapebench tracks=", "tapevoices ")):
                f |= dict(kv.split("=", 1) for kv in rep.split()[1:])
            elif rep.startswith("blocktime "):
                bt = dict(kv.split("=", 1) for kv in rep.split()[1:])
        name = what.replace("t", "").replace("c1p20", " core 1") + (" + web page" if web else "")
        if "low_ms" not in f or "vreads" not in f or not bt:
            print(f"  {name}: no result")
            rows.append({"run": name, "error": r.replies[-1] if r.replies else "no reply"})
            continue
        if took > secs + 40:        # (the pool's writing and reading back take up to 20)
            print(f"  ! {name}: answered after {took:.0f} s: core 0 left the harness no time?")
        low = [int(x) for x in f["low_ms"].split(",") if x != "-"]
        bad = [k for k in ("dry", "lost", "bad", "over_blocks", "late_blocks", "underruns") if int(f[k])]
        if any(int(x) for x in f["fifo_dry"].split(",")):
            bad.append("fifo_dry")
        if low and min(low) < TAPE_LOW_MS:
            bad.append("low_ms")
        web_s = sorted(times)[len(times) // 2] if times else None
        rows.append({"run": name, **f, "block_avg_us": float(bt["avg_us"]), "block_max_us": int(bt["max_us"]),
                     "blocks": int(bt["n"]), "took_s": round(took, 1),
                     "web_median_s": web_s, "web_loads": len(times), "problems": bad})
        print(f"  {name:21s} least read-ahead {min(low) if low else '-'} ms, take waited {f['wbehind_ms']} ms; card reads avg "
              f"{f['ravg_ms']}, slowest {f['rmax_ms']} ms, writes {f['wavg_ms']}, {f['wmax_ms']}; tape {f['mix_us']} us of a "
              f"block, all {bt['avg_us']}, slowest {bt['max_us']}; voices' slowest read {f['vrmax_ms']} ms"
              + (f"; page {web_s:.2f} s" if web_s else "") + " -> " + (", ".join(f"{k} {f[k]}" for k in bad) or "OK"))
    s.save("tape", {"label": label, "seconds": secs, "runs": rows})


def step_clean(s, args):
    names = ["SESSION_1MB", "SESSION_cues", "SESSION_ka", "SESSION_kb", "VOCT_TONE"]
    kp = os.path.join(s.args.out, "kits.txt")
    if os.path.exists(kp):
        names += [n.strip() for n in open(kp) if n.strip()]
    for n in names:
        for ext in ("RAW", "JSN", "PKS"):
            s.do(f"rm:/USR/{n}.{ext}", quiet=True)     # a missing PKS or JSN is fine
    if os.path.exists(kp):
        os.remove(kp)
    code, body, _ = s.http("GET", "/api/sounds") if s.host else (0, b"", 0)
    left = [n for n in names if n.encode() in body]
    print(f"  deleted {', '.join(names)}; left: {left or 'none'}")
    s.save("clean", {"names": names, "left": left})


STEPS = {"check": step_check, "input": step_input, "codec": step_codec, "i2s": step_i2s, "monitor": step_monitor,
         "web": step_web, "freesound": step_freesound, "kit": step_kit, "cv": step_cv, "voct": step_voct,
         "sdread": step_sdread, "tape": step_tape, "clean": step_clean}


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    target = ap.add_mutually_exclusive_group(required=True)
    target.add_argument("--port", help="the module's serial port")
    target.add_argument("--sim", action="store_true", help="the simulator instead")
    ap.add_argument("--host", help="the module's address, for the web steps")
    ap.add_argument("--out", default="module-out", help="results folder (default module-out)")
    ap.add_argument("--sim-binary", default=os.path.join(here, "..", "..", "sim", "build", "straempler-sim"))
    ap.add_argument("--sd", help="simulator: SD card image")
    ap.add_argument("--audio-in", help="simulator: WAV file as the codec input")
    ap.add_argument("--loopback", action="store_true", help="simulator: the outputs patched into the inputs")
    ap.add_argument("--http-port", type=int, default=8098, help="simulator: web server port")
    ap.add_argument("step", choices=sorted(STEPS))
    ap.add_argument("arg", nargs="?", help="input: a label; freesound: the search")
    args = ap.parse_args()
    s = Session(args)
    try:
        if args.sim:
            s.do("wait:3000 idle")
        print(f"== {args.step} {args.arg or ''}".rstrip())
        STEPS[args.step](s, args)
    finally:
        s.close()


if __name__ == "__main__":
    main()
