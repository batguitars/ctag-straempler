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
  - the web page and REST API (on a free port), a freesound search and download from a fake
    freesound (no network needed), the download chosen and converted, a sample upload
  - the boot logo over the web page: refused unless the screen can show it (the current
    one kept), stored, returned, shown at boot exactly, removed
  - the audio input (External In) fed a test tone (simulator --audio-in): silent when
    off, passed through at unity gain when on, volume and pan acting as set
  - recording from the input (Rec menu): started by a press, a gate or the level threshold,
    stopped by a press, the gate or the maximum length (exact); a threshold not reached and
    cancelled leaves no file; mono; the files' content, names and JSN; the settings kept in
    CONFIG.JSN; a recording chosen for a slot plays
  - Rec > Edit: the list starts on a new recording; the waveform view's length, zoom and
    cursor; peak files equal to the RAW's peaks (written while recording, or made when an
    upload is first opened); copies of a Freesound sound and of a recording, identical,
    the copy's JSN keeping author, URL and license
  - the waveform view's actions: a grid, start, end (slices outside dropped), deleting and
    adding slices, markers kept in the JSN; a slice played into the output (the preview);
    trimming to a new file (exact content, markers moved along, its peak file); automatic
    slices on a recording of clicks, each at a click
  - Slice play mode: each trigger plays the next slice of the sound's markers (wrapping),
    a CV on the matrix destination V1 Slice picks one; each slice sounds at its own pitch
  - managing recordings: the web page's sound list and WAV download (USR sounds only),
    Delete (asks first, refused for a sound in a slot), Rename (the slot and markers follow)
  - the button rule (short: open/select, long: one step back), Rec > Monitor, kits
  - V/oct: Pitch CV on a module whose CV 1 reads 2 % high with 0 V shifted, More > Calibrate
    CV (0 V, C1, C3), then each volt an octave to a cent and +2 V the sample's own pitch
  - above the sample's pitch: 1.5 times to a cent, held at two octaves up past +4 V, no
    jump at twice the speed; the anti-aliasing (PB_ANTIALIAS) takes a folding tone down
  - what a power cut or a broken-off upload leaves behind (the settings, a bank, a sound of the
    same name), banks with long names, missing or impossible values, a 23 ms
    loop, and Start moved (also by a CV): nothing of the file's beginning is heard
  - a CV on Speed: at 0 % it changes nothing, turning a sound round it plays whole notes; the
    Delay switched on starts empty; 600 sounds in the lists; Sound and Settings without CONFIG.JSN
  - the Delay's Time by hand and by a CV: the echoes go there an octave up or down, and are then as before
  - no AddressSanitizer, LeakSanitizer or UndefinedBehaviorSanitizer report

Each phase is a function (@phase) with a card of its own and takes nothing from another: any of them
runs alone (--phases 29,36). ci_par.py runs all of them, two at a time.

  ci_test.py [--sim-binary sim/build/straempler-sim] [--out ci-out] [--phases 29,36]
"""
import gzip
import argparse
import array
import http.server
import json
import re
import math
import os
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import th          # noqa: E402
import compare     # noqa: E402

OUT_RATE = 44100
LEAVE = "long idle long idle long idle"                                 # from a voice's Source page to the main menu

failures = []
HTTP_PORT = 0     # the simulator's web server (a free port, set in main)
FAKE = None       # the fake freesound (FakeFreesound)
OUT = "ci-out"    # logs and card images (--out)
BASE = None       # the image every phase's card is copied from (base_card)
API_KEY = "myapikey"   # ci-card/CONFIG.JSN's placeholder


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


class FakeFreesound:
    """freesound.org and cdn.freesound.org for the simulator (--freesound): a search with
    one result, the sound info of sound 999001, whose preview is 578526's MP3 (48 kHz)"""
    SOUND = 999001

    def __init__(self, mp3_path):
        self.mp3 = open(mp3_path, "rb").read()
        self.requests = []    # (path, the token was right)
        self.cut = False      # the preview breaks off half way
        self.key = API_KEY
        fake = self

        class Handler(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.0"

            def log_message(self, *args):
                pass

            def reply(self, code, body, ctype="application/json", length=True):
                self.send_response(code)
                self.send_header("Content-Type", ctype)
                if length:
                    self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                url = urllib.parse.urlsplit(self.path)
                q = urllib.parse.parse_qs(url.query)
                fake.requests.append((url.path, q.get("token") == [fake.key]))
                if url.path.startswith("/apiv2/") and q.get("token") != [fake.key]:
                    return self.reply(401, b'{"detail": "Invalid token"}')
                if url.path == "/apiv2/search/":
                    # no Content-Length: the end of the body is the end of the connection
                    res = {"count": 1, "results": [{"id": fake.SOUND, "name": "CI download test",
                                                    "username": "ci", "duration": 0.458,
                                                    "previews": {"preview-lq-mp3": f"https://cdn.freesound.org/previews/{fake.SOUND}-lq.mp3",
                                                                 "preview-hq-mp3": f"https://cdn.freesound.org/previews/{fake.SOUND}-hq.mp3"}}]}
                    return self.reply(200, json.dumps(res).encode(), length=False)
                if url.path == f"/apiv2/sounds/{fake.SOUND}/":
                    info = {"id": fake.SOUND, "name": "CI download test", "username": "ci",
                            "description": "578526's preview under another id", "tags": ["ci"],
                            "license": "http://creativecommons.org/publicdomain/zero/1.0/",
                            "url": "https://freesound.org/s/578526/", "duration": 0.458,
                            "previews": {"preview-hq-mp3": f"https://cdn.freesound.org/previews/{fake.SOUND}-hq.mp3"}}
                    return self.reply(200, json.dumps(info).encode())
                if url.path == f"/previews/{fake.SOUND}-hq.mp3" and fake.cut:
                    self.send_response(200)
                    self.send_header("Content-Length", str(len(fake.mp3)))
                    self.end_headers()
                    self.wfile.write(fake.mp3[:len(fake.mp3) // 2])
                    return None
                if url.path == f"/previews/{fake.SOUND}-hq.mp3":
                    return self.reply(200, fake.mp3, "audio/mpeg")
                return self.reply(404, b'{"detail": "Not found."}')

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.url = f"http://127.0.0.1:{self.server.server_address[1]}"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()


def web(method, path, body=None, headers=None):
    """(status, body) of a request to the simulator's web server"""
    req = urllib.request.Request(f"http://127.0.0.1:{HTTP_PORT}{path}", data=body, method=method,
                                 headers=headers or {})
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()
    except OSError as e:
        return 0, str(e).encode()


def web_json(method, path):
    code, body = web(method, path)
    try:
        return code, json.loads(body)
    except ValueError:
        return code, None


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


# Phases that test turning itself: the encoder turns in real time there. In the others a long turn
# comes as late clicks (lfwd, lbwd: all at once, one step each), which takes no time.
REAL_TURNS = ("30", "37", "38", "39")
LONG_TURN = 8


class Run:
    """one simulator session on the card image: command lines (do), HTTP requests in between,
    then finish(): log, exit code and sanitizer checks. With lines, it runs them and finishes."""
    last_one = None

    def __init__(self, sim, img, name, lines=None, audio_in=None, loopback=False, no_wifi=False):
        self.name, self.log, self.results, self.ok = name, [], [], True
        Run.last_one = self
        self.counter = [0]
        self.t = th.open_target(sim_binary=sim, timeout=60, sim_args=[
            "--sd", img, "--http-port", str(HTTP_PORT), "--freesound", FAKE.url]
            + (["--audio-in", audio_in] if audio_in else []) + (["--loopback"] if loopback else [])
            + (["--no-wifi"] if no_wifi else []))
        if lines is not None:
            for cmd in lines:
                self.do(cmd)
            self.finish()

    def _log_line(self, line, log=False):
        self.log.append(line)

    def do(self, cmd):
        if not self.ok:
            return None
        if self.name.split("-")[0] not in REAL_TURNS:
            cmd = re.sub(r"(?<!\S)([fb]wd):(\d+)(?!\S)",
                         lambda m: ("l" if int(m[2]) >= LONG_TURN else "") + m[0], cmd)
        r = th.run_line(self.t, cmd, self.counter, timeout=60, save=False, on_line=self._log_line)
        self.results.append(r)
        self.ok = r.ok
        return r

    def finish(self):
        name = self.name
        self.t.p.stdin.close()
        self.log += self.t.p.stdout.read().splitlines()   # what it says on its way out (LeakSanitizer)
        code = self.t.p.wait(timeout=30)
        check(self.ok, f"{name}: all commands answered ({'; '.join(r.cmd for r in self.results if not r.ok) or 'none failed'})")
        check(code == 0, f"{name}: the simulator exits cleanly (code {code})")
        bad = [line for line in self.log if "Sanitizer" in line or "runtime error" in line]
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

    def last(self, cmd):
        """the state after cmd, or {}"""
        res = self.do(cmd + " state")
        return res.states[-1] if res and res.states else {}

    def area(self, cmd, x0, y0, x1, y1):
        """the screen's pixels there after cmd"""
        res = self.do(f"{cmd} shot")
        if not res or not res.shots:
            return None
        rgb = res.shots[-1][1].rgb
        return b"".join(rgb[(y * 320 + x0) * 3:(y * 320 + x1) * 3] for y in range(y0, y1))

    def loud(self, cmd):
        """the levels of 50 ms each from the strike after cmd"""
        res = self.do(cmd + " gate:1=off wait:100 rec:400 gate:1=on audio")    # from the strike
        return [x[1] for x in res.audio[0][2]] if res and res.audio else []


def walk(run, steps):
    """runs (command, expected menu_name, expected browser name or None) steps, each with a
    state, and stops at the first screen that is not the expected one: (True, "") or
    (False, where it ended up), so a step that goes astray is reported where it happens"""
    for cmd, menu, name in steps:
        res = run.do(cmd + " state")
        st = res.states[-1] if res and res.states else {}
        got, br = st.get("menu_name"), (st.get("browser") or {}).get("name")
        if got != menu or (name and br != name):
            return False, f"after '{cmd}': on {got} (browser {br}), expected {menu}" + (f" ({name})" if name else "")
    return True, ""


def turn_to(run, name):
    """turns the encoder on a list until name is framed; False if it is not there"""
    res = run.do("state")
    for _ in range(40):
        br = (res.states[-1].get("browser") if res and res.states else None) or {}
        if br.get("name") == name:
            return True
        res = run.do("fwd:1 wait:60 state")
    return False


def load_now(run, cmd, still="idle"):
    """cmd ends with the press that loads a preset or bank; changes that are not saved: asked, Yes"""
    res = run.do(f"{cmd} {still} state")
    st = res.states[-1] if res and res.states else {}
    asked = str((st.get("browser") or {}).get("name") or "").startswith("Not saved!")
    if asked:
        run.do("fwd:1 press idle wait:800")
    return asked


def matrix_set(run, cv, group=None, dest=None, amount=None):
    """Play > CV Matrix from anywhere: CV cv's destination (group, then dest in its list; only
    group for "None") and amount (None: left as it is); ends in the main menu on Play"""
    ok = True
    # 9 on: the LFOs; one that moves something never leaves the page still
    still = "idle" if cv <= 8 else "wait:300"
    run.do(f"tab:play idle bwd:1 press {still} fwd:{cv - 1} press {still} fwd:2")
    if group:
        run.do("press idle")
        ok = turn_to(run, group)
        run.do("press idle")
        if dest:
            ok = turn_to(run, dest) and ok
            run.do(f"press {still}")
    if amount is not None:
        run.do(f"bwd:1 press fwd:200 bwd:{100 - amount} press" if amount < 100 else "bwd:1 press fwd:200 press")
    run.do(f"long {still} long {still} long {still} tab:main {still}")
    return ok


def wait_menu(run, menu, secs):
    """polls the state until the menu is menu (e.g. the end of a decode); False after secs"""
    for _ in range(int(secs * 2)):
        res = run.do("wait:500 state")
        if res and res.states and res.states[-1].get("menu_name") == menu:
            return True
    return False


def open_sounds(run, voice, kind):
    """from anywhere, Play > Voice > Sound and its Freesound or My sounds list (kind
    "fs"/"user"): the state on it, or {}. The page opens on the kind the voice has, so the
    list first opened may be the other one"""
    want = "slot_filebrowser" if kind == "fs" else "slot_user"
    run.do(f"tab:play idle {'fwd:1 ' if voice == 2 else ''}press idle fwd:9 press idle press bwd:9 press idle fwd:1 press idle")
    for turn in ("", "fwd:1 "):
        res = run.do(f"{turn}press wait:800 state")       # (the lists animate: idle would not end)
        st = res.states[-1] if res and res.states else {}
        if st.get("menu_name") == want:
            return st
        run.do("long idle press idle")
    return {}


def choose_for_slot(run, slot, kind, name):
    """from anywhere, chooses the sound name for voice slot (1, 2) in its Freesound or My
    sounds list (kind "fs"/"user") and leaves to the main menu (on Play): (True, "") or
    (False, where it went astray). A Freesound sound may be decoded first: that is waited
    for (up to 30 s) until the voice's page is back."""
    browser = "slot_filebrowser" if kind == "fs" else "slot_user"
    if not open_sounds(run, slot, kind):
        return False, f"voice {slot}'s list {browser} did not open"
    res = run.do("state")
    for _ in range(80):        # the browser opens on the slot's sound: turn to name
        st = res.states[-1] if res and res.states else {}
        br = st.get("browser") or {}
        if st.get("menu_name") != browser:
            return False, f"browsing for {name}: on {st.get('menu_name')}, expected {browser}"
        if br.get("name") == name:
            break
        res = run.do("fwd:1 wait:300 state")
    else:
        return False, f"{name} is not in the {browser} list"
    run.do("press wait:300")
    if not wait_menu(run, "macro_osc", 30):
        return False, f"choosing {name} did not end on the voice's Source page within 30 s"
    return walk(run, [(LEAVE, "main", None)])


def browse_to(run, nav, name):
    """opens a file browser (nav) and turns the encoder until it shows the sound name (the
    browser's order is the card's directory order, which tests must not assume); False if
    it is not there"""
    r = run.do(nav + " state")
    for _ in range(64):
        br = (r.states[-1].get("browser") if r and r.states else None) or {}
        if br.get("name") == name:
            return True
        if not br or br.get("index", 0) >= br.get("count", 0) or not run.ok:
            return False
        r = run.do("fwd:1 wait:300 state")
    return False


def browse_sounds(run, voice, kind, name):
    """open_sounds, then turned to the sound name; False if it is not there"""
    return bool(open_sounds(run, voice, kind)) and browse_to(run, "wait:50", name)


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


# 5 presses within 3 s, apart: the UI drops a press it gets to within 120 ms of the last
# release (its debounce), which on a busy computer lost one of five quick ones
GAME_ENTER = "press wait:120 press wait:120 press wait:120 press wait:120 press"


PHASES = {}       # number: function, in the order of the file (numbers are names: they say nothing about the order)


def phase(nr):
    """one phase of the CI: a function that gets the simulator's binary and makes its own card"""
    def add(f):
        assert nr not in PHASES, nr
        PHASES[nr] = f
        return f
    return add


@phase("37")
def game_phase(sim):
    """The easter egg (components/game): in and out, its controls, the screen given back.
    Its rules have a unit test (sim/tests/asteroids_test.c)."""
    print("== 37: the easter egg: 5 presses on About; turn, thrust, fire, hyperspace; hold to leave")
    img = card_image(sim, "37")
    r = Run(sim, img, "37-game")
    enter = GAME_ENTER + " wait:300 state"
    r.do("wait:2500 tab:more idle fwd:2 idle press idle press press press press state")     # four presses
    r.do("wait:3100 press state")                               # the fifth too late
    r.do("wait:3100 " + enter)                                  # five: the title
    r.do("trig:1 fwd:2 wait:200 state trig:2 wait:200 state")   # only fire starts it
    r.do("fwd:18 wait:500 state gate:1=150 wait:50 state trig:2 trig:2 wait:100 state")
    r.do("press wait:50 state long wait:300 state")             # hyperspace; 0.8 s does not leave
    r.do("saver wait:200 state trig:1 wait:100 state")          # a trigger wakes the screen
    r.do("press:1700 wait:300 state fwd:1 press idle state")    # out; the encoder works at once
    r.do("tab:rec wait:500 press wait:500 tab:more idle press idle " + enter)      # not while recording
    r.finish()
    s = r.states()
    names = [x["menu_name"] for x in s]
    g = [x.get("game") or {} for x in s]
    check(len(s) == 15, f"all states answered ({len(s)} of 15)")
    if len(s) != 15:
        return
    check(names[0] == "about" and names[1] == "about", f"four presses, or a late fifth, do nothing ({names[:2]})")
    check(names[2] == "game" and g[2].get("state") == "title", f"five presses within 3 s: the game ({names[2]}, {g[2].get('state')})")
    check(g[3].get("state") == "title" and g[4].get("state") == "level" and g[4].get("ships") == 3,
          "trigger 2 starts it, trigger 1 and the encoder do not")
    check(g[4].get("shots") == 0, "the press that starts it is no shot")
    check(g[5].get("state") == "play" and g[5].get("angle") == 90, f"18 clicks: a quarter turn ({g[5].get('angle')} degrees)")
    check(g[6].get("x", 0) > g[5].get("x", 999), f"trigger 1: thrust, to the right ({g[5].get('x')} -> {g[6].get('x')})")
    check(g[7].get("shots") == 2, f"trigger 2, two 10 ms pulses: two shots ({g[7].get('shots')})")
    check(g[8].get("jumps") == 1, "the encoder's button: hyperspace")
    check(names[9] == "game", "held 0.8 s: still in the game")
    check(s[10]["screensaver"] and not s[11]["screensaver"] and names[11] == "game", "a trigger wakes the screen in the game")
    check(names[12] == "main" and not g[12] and not s[12]["unsaved"], f"held 1.7 s: the main menu ({names[12]}), the preset unchanged")
    check(names[13] == "play", f"after it the encoder's first click and press work ({names[13]})")
    check(names[14] == "about" and not g[14], f"not while recording ({names[14]})")


@phase("38")
def game_mute_phase(sim):
    """During the game only its own sounds are heard (none on its title), and its buttons play no voice (audioGame)."""
    print("== 38: the easter egg's sound: the voices, External In and reverb silent during it, back after it")
    img = os.path.join(OUT, "card-game.img")
    compare.make_card(sim, os.path.join(HERE, "ci-card"), img)      # its own card: the settings start as new
    tone = os.path.join(OUT, "game-tone.wav")
    with open(tone, "wb") as f:
        n = 44100
        f.write(b"RIFF" + struct.pack("<I", 36 + 4 * n) + b"WAVEfmt " +
                struct.pack("<IHHIIHH", 16, 1, 2, 44100, 44100 * 4, 4, 16) + b"data" + struct.pack("<I", 4 * n))
        f.write(b"".join(struct.pack("<hh", v, v) for v in
                         (int(4096 * math.sin(2 * math.pi * 440 * i / 44100)) for i in range(n))))
    r = Run(sim, img, "38-game-mute", audio_in=tone)
    r.do("wait:2500 idle")
    # both voices on the Macro Osc (voice 1 in Latch), Reverb on; the voices alone, then External In too
    r.do("tab:play idle press idle fwd:8 press fwd:1 press fwd:1 press idle press fwd:1 press idle")
    r.do("tab:play idle fwd:1 press idle fwd:9 press idle press fwd:1 press idle")
    r.do("tab:play idle fwd:2 press idle fwd:2 press idle press fwd:1 press idle")
    r.do("tab:main gate:1=on wait:100 gate:1=off gate:2=on wait:300 rec:300 audio state")
    r.do("gate:2=off tab:play idle fwd:2 press idle fwd:1 press idle press fwd:1 press idle")
    r.do("tab:main gate:2=on wait:300 rec:300 audio state")
    r.do(f"tab:more idle fwd:2 idle press idle {GAME_ENTER} wait:300 rec:300 audio state")
    r.do("gate:2=off trig:2 wait:100 rec:1500 gate:1=on fwd:3 trig:2 wait:100 trig:2 gate:2=on wait:600 audio state")
    r.do("press:1700 wait:300 rec:300 audio state")         # out, both buttons still held
    r.do("gate:1=off gate:2=off rec:300 audio state")       # let go
    r.do("gate:1=on wait:100 gate:1=off wait:300 state gate:2=on wait:300 rec:300 audio state gate:2=off")
    r.finish()
    s, a = r.states(), r.audio()
    check(len(s) == 8 and len(a) == 7, f"all states and recordings ({len(s)} of 8, {len(a)} of 7)")
    if len(s) != 8 or len(a) != 7:
        return
    on = [[v["reader"]["adsr"] != 0 for v in x["voices"]] for x in s]
    peak = [max(row[3] for row in x) for x in a]
    check(on[0] == [True, True] and peak[0] > 500 and on[1] == [True, True] and peak[1] > 500,
          f"before it: both voices and the input sound ({on[:2]}, peaks {peak[:2]})")
    check(s[2]["menu_name"] == "game" and peak[2] == 0 and on[2] == [False, False],
          f"in it: digital silence, the voices ended (peak {peak[2]}, {on[2]})")
    g = s[3].get("game") or {}
    check(g.get("state") in ("level", "play") and g.get("shots", 0) >= 2 and 1000 < peak[3] < 32000 and on[3] == [False, False],
          f"thrust and fire: the game's sounds, no voice ({g.get('shots')} shots, peak {peak[3]}, {on[3]})")
    check(s[4]["menu_name"] == "main" and peak[4] > 500 and on[4] == [False, False],
          f"after it: the input again, buttons still held start nothing (peak {peak[4]}, {on[4]})")
    check(on[5] == [False, False], f"letting them go starts nothing ({on[5]})")
    check(on[6] == [True, False], f"the first press starts the voice in Latch ({on[6]})")
    check(on[7] == [True, True] and peak[6] > 500, f"and the one in Gate ({on[7]})")


@phase("39")
def late_click_phase(sim):
    """Fast turning is judged by when the encoder clicked, not by when the menus got to it."""
    print("== 39: clicks and presses that waited for a busy screen: one step each, each press counts")
    img = os.path.join(OUT, "card-clicks.img")
    compare.make_card(sim, os.path.join(HERE, "ci-card"), img)
    r = Run(sim, img, "39-late-clicks")
    r.do("wait:2500 idle tab:play idle press idle press state")       # Voice 1 > Volume
    for cmd in ("lbwd:20", "lfwd:5", "fbwd:5"):
        r.do(cmd + " wait:300 state")
    r.do("press long idle long idle long idle tab:play wait:500 state")
    r.do("wait:500 lpress:2 wait:600 state wait:900 llong wait:900 llong wait:600 state")   # Voice 1, its first row; let go of it, back
    r.do("tab:more idle fwd:2 idle press idle wait:1500 lpress:4 wait:500 state lpress:1 wait:500 state")     # the egg: 5 presses
    r.finish()
    m = [x["menu_name"] for x in r.states()[4:]]
    check(m == ["play", "voice", "play", "about", "game"], f"late presses: each counts, a long one is long ({m})")
    v = [x["voice_settings"][0]["volume"] for x in r.states()[:4]]
    check(len(v) == 4 and v[1] == v[0] - 20 and v[2] == v[1] + 5, f"20 late clicks down, 5 up: one step each ({v[:3]})")
    check(len(v) == 4 and v[3] < v[2] - 5, f"5 fast clicks: more than 5 ({v[2:]})")
def tone_raw(hz, secs, amp=8000):
    return b"".join(struct.pack("<hh", v, v) for v in
                    (int(amp * math.sin(2 * math.pi * hz * i / 44100)) for i in range(int(44100 * secs))))


@phase("42")
def game_best_phase(sim):
    """The game's best score on the card, and who may send the module a POST (its own cards)."""
    print("== 42: the easter egg's best score is kept on the card; POST requests from other web pages")
    base = os.path.join(HERE, "ci-card")

    def card(name, files):
        d, img = os.path.join(OUT, "card-" + name), os.path.join(OUT, name + ".img")
        shutil.rmtree(d, ignore_errors=True)
        shutil.copytree(base, d, ignore=shutil.ignore_patterns("README.md"))
        for rel, text in files.items():
            with open(os.path.join(d, rel), "w") as f:
                f.write(text)
        compare.make_card(sim, d, img)
        return img

    def best_on(img):
        path = find(export(sim, img, "card-best"), "GAME.JSN")
        return open(path).read() if path else None

    to_game = f"wait:2000 tab:more idle fwd:2 idle press idle {GAME_ENTER} wait:300 state"
    best = lambda r: [(x.get("game") or {}).get("best") for x in r.states()]

    img = card("42-best", {"GAME.JSN": '{"best":10}'})
    r = Run(sim, img, "42-best")
    r.do(to_game)
    check(best(r)[-1:] == [10], f"the card's best score is shown ({best(r)[-1:]})")
    r.do("press:1700 wait:500 state")
    check(best_on(img) == '{"best":10}', "a visit without a better score writes nothing")
    r.do("tab:more idle press idle " + GAME_ENTER + " wait:300 trig:2 wait:1700 gate:2=on")
    for _ in range(12):             # turning and firing until a rock is hit
        r.do("fwd:9 wait:900 fwd:9 wait:900 state")
        if (best(r)[-1] or 0) > 10:
            break
    r.do("gate:2=off state press:1700 wait:700 state")
    now = best(r)[-2]
    check((now or 0) > 10, f"a rock hit beats it ({now})")
    # POST from a page: its own (Origin is the address it was loaded from), another one, none
    host = f"127.0.0.1:{HTTP_PORT}"
    slot, fs = "/api/slots?slot=9", "/api/freesound/download?id=x"      # (wrong on purpose: 400 when let through)
    code = lambda path, origin: web("POST", path, b"", {"Origin": origin} if origin else None)[0]
    for path in (slot, fs):
        got = [code(path, o) for o in (None, "http://" + host, "http://example.com", "null", "http://" + host + ".example.com")]
        check(got == [400, 400, 403, 403, 403], f"POST {path.split('?')[0]}: none, own page, three others: {got}")
    r.finish()
    text = best_on(img)
    saved = json.loads(text or "{}").get("best", 0)     # (a last shot or a crash may score while the button is held)
    check(saved >= (now or 0) > 10, f"left: the new one is on the card ({text}, {now} just before)")
    r = Run(sim, img, "42-again", [to_game], no_wifi=True)
    check(best(r)[-1:] == [saved], f"after a restart it is still there ({best(r)[-1:]})")
    for name, files, want in (("42-bad", {"GAME.JSN": '{"best":"x'}, 0), ("42-huge", {"GAME.JSN": '{"best":1e30}'}, 0),
                              ("42-cut", {"GAME.JSN.NEW": '{"best":77}'}, 77)):
        r = Run(sim, card(name, files), name, [to_game], no_wifi=True)
        check(best(r)[-1:] == [want], f"{name[3:]}: {want} ({best(r)[-1:]})")


@phase("44")
def worm_phase(sim):
    """The WORM as a voice's source (its own card, presets written for it)."""
    print("== 44: the WORM: its page and modes; on both voices; the CV matrix, Pitch and Speed; presets")
    d, img = os.path.join(OUT, "card-44"), os.path.join(OUT, "44.img")
    shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "ci-card"), d, ignore=shutil.ignore_patterns("README.md"))
    path = os.path.join(d, "CONFIG.JSN")
    cfg = json.load(open(path))
    cfg["settings"].update(preset="PLAIN", bank="DEFAULT")
    with open(path, "w") as f:
        json.dump(cfg, f)
    os.makedirs(os.path.join(d, "BANKS"), exist_ok=True)
    voice = {"volume": "100", "adsr_attack": "1", "adsr_sustain": "100", "adsr_release": "20"}
    worm = lambda mode, speed=60, **kw: dict(voice, macro_osc={"source": "2"}, worm=dict(
        {"mode": str(mode), "x": "50", "y": "50", "z": "50", "speed": str(speed)}, **kw))
    none = [{"amount": "0", "destination": "0"} for _ in range(8)]
    presets = [("PLAIN", voice, voice), ("BOTH", worm(4), worm(5)), ("NVP", worm(60, 100), voice),
               ("SECOND", voice, worm(24, x="10", y="20", z="30")),
               ("BEND", worm(11, 100, x="30", y="0", z="0"), voice),
               ("WORDS", dict(worm(38, text="'" * 20), pitch_cv_active="2"), voice),
               ("RAW", worm(7, x="100", values_mode="7", values="00" + "3c" * 10), voice),
               ("ROW0", worm(4), voice), ("HEAVY", worm(53, 100), worm(53, 100)),
               ("ONCE", worm(43, once="1"), worm(43))]
    speed_row = none[:2] + [{"amount": "0", "destination": "4"}] + none[3:]         # CV 3 to V1 Speed, 0 %
    with open(os.path.join(d, "BANKS", "DEFAULT.JSN"), "w") as f:
        json.dump({"bank": [{"presetName": n, "paramData": {"voiceParameters": [a, b], "modMatrixParameters": speed_row if n == "ROW0" else none}}
                            for n, a, b in presets]}, f)
    compare.make_card(sim, d, img)
    r = Run(sim, img, "44-worm", no_wifi=True)
    state = lambda cmd: ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    voices = lambda cmd: (state(cmd).get("voices") or [{}, {}])
    worm_of = lambda v, cmd: voices(cmd)[v].get("worm") or {}
    quiet_v2 = lambda: r.do("gate:2=off wait:200")          # (a sounding voice's waveform keeps the screen moving)
    PAGE = "gate:1=off gate:2=off tab:play idle {}press idle fwd:9 press idle"      # Voice > Source
    V1, V2, BACK = PAGE.format(""), PAGE.format("fwd:1 "), "long idle long idle long idle"
    ON = "gate:{0}=off wait:60 gate:{0}=on wait:100"
    load = lambda n: (load_now(r, f"gate:1=off gate:2=off tab:preset idle press idle press idle fwd:{n} idle press wait:1200"),
                      voices("tab:main idle"))[1]

    def loudest(cmd):
        res = r.do(cmd + " rec:450 audio")
        return max((x[3] for x in res.audio[0][2]), default=0) if res and res.audio else 0

    # the page: Source past the Macro Osc; the play screen's label
    st = state(f"wait:1500 {V1} press fwd:2 press idle shot:{OUT}/44-page.png {BACK}")
    first = (st.get("voices") or [{}])[0]
    r.do(f"tab:main idle {ON.format(1)} wait:300 shot:{OUT}/44-play-screen.png")
    # the other voice can have it too
    other = voices(f"{V2} press fwd:1 idle wait:200 fwd:1 idle shot:{OUT}/44-both.png press idle {BACK}")
    voices(f"{V2} press bwd:2 press idle {BACK}")
    # another mode names its own X, Y and Z; the page's title stays
    before = r.do(f"{V1} fwd:1 press idle shot:{OUT}/44-mode-1.png")
    after = r.do(f"fwd:1 bwd:1 idle fwd:7 idle shot:{OUT}/44-mode-8.png")
    part = lambda res, y0, y1, x0, x1: b"".join(res.shots[-1][1].rgb[(y * 320 + x0) * 3:(y * 320 + x1) * 3] for y in range(y0, y1)) \
        if res and res.shots else None
    title = [part(q, 22, 38, 262, 320) for q in (before, after)]
    labels = [part(q, 56, 104, 2, 150) for q in (before, after)]
    r.do("bwd:7 idle")
    # a mode of each kind, on its page: a strike, its loudest moment (that all 64 sound: ctest worm-sound)
    peaks, modes, KINDS = [], [], (0, 11, 27, 43, 59, 63)
    for was_m, m in zip((0,) + KINDS, KINDS):
        peaks.append(loudest((f"fwd:{m - was_m} " if m else "") + "gate:1=off wait:40 gate:1=on"))
        # Compost replays 10 ms of what was spoken, which can be a pause between words: struck again
        # (Frzn: a strike lets it listen, the next one holds that)
        for _ in range(8 if m >= 62 else 0):
            if peaks[-1] >= 300: break
            peaks[-1] = loudest("gate:1=off wait:40 gate:1=on")
        modes.append(worm_of(0, "").get("mode"))
    r.do(f"gate:1=off press idle fwd:1 press fwd:100 press idle {BACK}")
    x = worm_of(0, ON.format(1)).get("x")
    # Pitch an octave up: twice the speed; each mode at most as fast as the module can render it
    voices(f"{V1} fwd:1 press bwd:70 press fwd:1 press bwd:50 press idle {BACK}")
    normal = worm_of(0, ON.format(1)).get("speed")
    up = worm_of(0, f"gate:1=off tab:play idle press idle fwd:2 press fwd:12 press idle {BACK} {ON.format(1)}").get("speed")
    nvp = load(2)[0].get("engine"), worm_of(0, ON.format(1)).get("speed")
    # presets: one with it on both voices, each heard, with its own mode; one with it on voice 2
    both = [v.get("engine") for v in load(1)]
    each = [(loudest(f"gate:1=off gate:2=off wait:200 gate:{v + 1}=on wait:100"), worm_of(v, "").get("mode")) for v in (0, 1)]
    # Klatt at 4 times: twice with two of them, 4 times again when the other voice is a sample
    load(8)
    heavy = [worm_of(v, ON.format(v + 1)).get("speed") for v in (0, 1)]
    r.do(f"{V1} idle shot:{OUT}/44-speed-two.png {BACK} {V2} press bwd:2 press idle {BACK}")
    heavy.append(worm_of(0, ON.format(1)).get("speed"))
    second = load(3)
    # the matrix, on voice 2 (menu: mode 24, X 10 %, Y 20 %, Z 30 %, normal speed)
    group, got = "Voice 2: WORM", {}
    for i, what in enumerate(("X", "Y", "Z", "Speed")):
        ok = matrix_set(r, 3, group, "V2 WORM " + what, None if i else 100)
        got[what] = [ok] + [round(worm_of(1, f"cv:3={cv} {ON.format(2)}").get(what.lower(), -1), 3) for cv in (0, 2048, 2560)]
        quiet_v2()
    matrix_set(r, 3, group, "V2 WORM Mode", 100)
    at = lambda n: 2048 + round(n * 2048 / 63)
    cv_modes = [worm_of(1, f"cv:3={at(5)} {ON.format(2)}").get("mode"),
                worm_of(1, f"cv:3={at(-9)} wait:200").get("mode"), worm_of(1, ON.format(2)).get("mode")]
    r.do("cv:3=off gate:1=off gate:2=off wait:200")
    # S&S Bend with the pitch bent to nothing, six words: it lost its place and read past its data
    # (the simulator's sanitizers stop it there)
    load(4)
    r.do(f"{V1} fwd:4 press idle")
    bent = [loudest(("fwd:20 " if z else "") + "gate:1=off wait:40 gate:1=on wait:700") for z in range(6)]
    bent_at = worm_of(0, f"gate:1=off press idle {BACK}")
    # the Live page names it as the voice's sound, whichever voice has it
    live = []
    for n in (3, 5):
        load(n)
        res = r.do(f"gate:1=off gate:2=off tab:main idle long idle shot:{OUT}/44-live-{n}.png")
        live.append([part(res, 46, 72, x + 20, x + 150) for x in (2, 163)])
        r.do("long idle")
    # Pitch CV on: normal speed at 0 V (a sample's is at +2 V)
    by_cv = [round(worm_of(0, f"cv:1={cv} {ON.format(1)}").get("speed", 0), 2) for cv in (836, 836 - 588, 836 + 588, 2012)]
    # the text: apostrophes only (SAM says nothing), then a q typed after them; cancelled: as it was
    r.do("cv:1=off")
    LAST = f"gate:1=off {V1} fwd:6 press idle"
    texts = [loudest(ON.format(1))]
    r.do(f"{LAST} press idle shot:{OUT}/44-text.png bwd:1 press idle shot:{OUT}/44-text-row.png {BACK}")
    texts.append(loudest(ON.format(1)))
    typed = worm_of(0, "").get("text")
    r.do(f"{LAST} press idle long idle {BACK}")
    kept = worm_of(0, "").get("text")
    # the values: Energy 0 is silent; turned up on its page; put back
    load(6)
    raw = [loudest(ON.format(1))]
    r.do(f"{LAST} press idle fwd:100 idle press idle shot:{OUT}/44-values.png long idle {BACK}")
    raw.append(loudest(ON.format(1)))
    edited = worm_of(0, "")
    r.do(f"{LAST} bwd:1 press idle shot:{OUT}/44-values-reset.png long idle {BACK}")
    back = worm_of(0, "")
    load(7)
    row0 = [worm_of(0, f"cv:3={cv} {ON.format(1)}").get("speed") for cv in (0, 1200, 4095)]
    r.do("cv:3=off gate:1=off")
    r.do(f"{V1} fwd:1 press fwd:51 press fwd:5 press idle shot:{OUT}/44-values-39.png long idle fwd:3 press bwd:13 press fwd:5 press idle shot:{OUT}/44-values-240.png long idle {BACK}")
    # Play: a word once a trigger, and silent while the gate stays on; the other voice's goes on;
    # from the page: Loop, then a mode without an end
    load(9)
    once = [loudest(ON.format(1)), loudest("wait:3000"), loudest(ON.format(1)),
            loudest(f"gate:1=off wait:300 {ON.format(2)} wait:3000")]
    PLAY = f"gate:1=off gate:2=off {V1} fwd:7"
    r.do(f"{PLAY} idle shot:{OUT}/44-play-once.png press fwd:1 press idle shot:{OUT}/44-play-loop.png {BACK}")
    once.append(loudest(f"{ON.format(1)} wait:3000"))
    was = worm_of(0, "").get("once")
    r.do(f"{PLAY} press fwd:1 press idle fwd:2 press bwd:50 fwd:7 press idle shot:{OUT}/44-play-raw.png {BACK}")
    once.append(loudest(f"{ON.format(1)} wait:3000"))
    now = worm_of(0, "")
    r.finish()
    check(once[0] > 300 and once[1] < 30 and once[2] > 300 and min(once[3:]) > 300 and was == "0" and now.get("once") == "1" and now.get("mode") == 7,
          f"Play: Once: a word a trigger; Loop and a mode without an end go on ({once}, {was!r}, {now.get('once')!r}, mode {now.get('mode')})")
    check(by_cv == [1, 0.5, 2, 4], f"Pitch CV: normal speed at 0 V (what no cable reads on the module), an octave a volt ({by_cv})")
    check(all(abs((v or 0) - 1) < 0.001 for v in row0), f"a CV on the voice's Speed at 0 % changes nothing ({row0})")
    check(live[0][1] and any(live[0][1]) and live[0][1] == live[1][0] and live[0][0] != live[1][0], "the Live page says WORM for the voice that has it")
    check(texts[0] < 300 < texts[1] and typed == "'" * 20 + "q" and kept == typed,
          f"a Text mode speaks what is typed ({texts}, {typed!r}, {kept!r})")
    check(raw[0] < 300 < raw[1] and edited.get("values") == "64" + "3c" * 10 and edited.get("values_mode") == "7",
          f"a value turned up on the Values page is heard ({raw}, {edited})")
    check("values" not in back, f"the values put back ({back})")
    check(first.get("engine") == "WORM" and first.get("panel_macro") == "Speak&Spell",
          f"Source WORM: the voice plays it, the play screen names the mode ({first.get('engine')}, {first.get('panel_macro')!r})")
    check(other[1].get("engine") == "WORM" and other[0].get("engine") == "WORM",
          f"both voices can have it ({[v.get('engine') for v in other]})")
    check(both == ["WORM", "WORM"] and all(p > 300 for p, _ in each) and [m for _, m in each] == [4, 5],
          f"two of them: each is heard, with its own mode ({both}, {each})")
    check(heavy == [2, 2, 4], f"a heavy mode's top speed: 2 with two WORMs, 4 with one ({heavy})")
    check(title[0] and any(title[0]) and title[0] == title[1] and labels[0] != labels[1],
          "another mode: the page names its X, Y and Z, and still says which voice")
    check(modes == list(KINDS) and min(peaks) >= 300, f"a mode chosen on the page sounds when struck (modes {modes}, peaks {peaks})")
    check(x == 1, f"X turned up: 1.0 ({x})")
    check(all(bent) and bent_at.get("mode") == 11 and bent_at.get("y") == 0 and bent_at.get("z") == 1,
          f"S&S Bend with its pitch bent to nothing keeps to its data (peaks {bent}, {bent_at})")
    check(abs((normal or 0) - 1) < 0.01 and abs((up or 0) - 2) < 0.02, f"Pitch +12: twice the speed ({normal}, {up})")
    check(nvp[0] == "WORM" and abs((nvp[1] or 0) - 2) < 0.01, f"NVP at 400 % is held to what the module can render ({nvp})")
    check([v.get("engine") for v in second] == ["Sampler", "WORM"] and second[1].get("panel_macro") == "Intelli Bank 1",
          f"a preset moves it to voice 2 ({[v.get('engine') for v in second]}, {second[1].get('panel_macro')!r})")
    want = {"X": [0.0, 0.1, 0.35], "Y": [0.0, 0.2, 0.45], "Z": [0.0, 0.3, 0.55], "Speed": [0.125, 1.0, 2.378]}
    check(all(got[k][0] and all(abs(a - b) < 0.02 for a, b in zip(got[k][1:], want[k])) for k in want),
          f"CV 3 on X, Y, Z and Speed: added to the menu's value ({got})")
    check(cv_modes == [29, 29, 15], f"a CV on Mode is taken at each trigger ({cv_modes})")


@phase("43")
def note_phase(sim):
    """How a sampler note begins and ends, sample by sample from the module's own recorder (its own card)."""
    print("== 43: notes begin with their attack, a short trigger ends its note, a CV's Start goes with its route")
    d, img = os.path.join(OUT, "card-43"), os.path.join(OUT, "43.img")
    shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "ci-card"), d, ignore=shutil.ignore_patterns("README.md"))
    path = os.path.join(d, "CONFIG.JSN")
    cfg = json.load(open(path))
    cfg["settings"].update(preset="PLAIN", bank="DEFAULT")
    cfg["slots"][0].update(name="LEVEL", file="/USR/LEVEL.RAW")
    with open(path, "w") as f:
        json.dump(cfg, f)
    for sub in ("USR", "BANKS"):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
    with open(os.path.join(d, "USR", "LEVEL.RAW"), "wb") as f:      # a constant: what comes out is the envelope
        f.write(struct.pack("<hh", 8000, 8000) * 88200)
    voice = {"volume": "100", "adsr_attack": "10", "adsr_decay": "10", "adsr_sustain": "100", "adsr_release": "20"}
    matrix = [{"amount": "0", "destination": "0"} for _ in range(8)]
    routed = [dict(m) for m in matrix]
    routed[2] = {"amount": "100", "destination": "14"}               # CV 3 to V1 Start
    with open(os.path.join(d, "BANKS", "DEFAULT.JSN"), "w") as f:
        json.dump({"bank": [{"presetName": n, "paramData": {"voiceParameters": [v, {}], "modMatrixParameters": m}} for n, v, m in
                            (("PLAIN", voice, matrix), ("ROUTED", voice, routed), ("LONG", dict(voice, adsr_release="500"), matrix))]}, f)
    compare.make_card(sim, d, img)
    r = Run(sim, img, "43-notes", no_wifi=True)
    last = lambda cmd: ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    voice1 = lambda st: (st.get("voices") or [{}])[0]
    load = lambda n: (load_now(r, f"tab:preset idle press idle press idle fwd:{n} idle press wait:1200"), last("tab:main wait:300"))[1]
    adsr = lambda st: (voice1(st).get("reader") or {}).get("adsr")

    def recorded(cmd):
        """the left channel of what the module plays during cmd"""
        r.do("tab:rec idle press wait:400 " + cmd)
        name = (last("press wait:1500").get("recorder") or {}).get("name")
        r.do("tab:main idle")
        p = find(export(sim, img, "card-43-out"), f"USR/{name}.RAW")
        return struct.unpack(f"<{os.path.getsize(p) // 2}h", open(p, "rb").read())[::2] if p else ()

    last("wait:1500 tab:rec idle fwd:1 press idle")
    for _ in range(8):
        if last("wait:50").get("recorder", {}).get("source") == "output":
            break
        r.do("fwd:1 wait:100")
    r.do("press idle bwd:1 idle fwd:2 press idle")                   # Start: at once
    for _ in range(4):
        if last("wait:50").get("recorder", {}).get("start") == "press":
            break
        r.do("fwd:1 wait:100")
    st = last("press idle bwd:2 idle tab:main idle").get("recorder", {})
    check(st.get("source") == "output" and st.get("start") == "press", f"the recorder takes the output, at once ({st.get('source')}, {st.get('start')})")

    def note_starts(x):
        """per note: the first sample's step, the largest one, and the ms until it is at 95 %"""
        out, i = [], 0
        while i < len(x):
            if x[i] > 8 and max(x[max(0, i - 40):i], default=0) <= 8:
                part = x[i - 1 if i else 0:i + 1500]
                top = next((k for k, v in enumerate(part) if v > 7600), None)
                if top is not None:
                    steps = [b - a for a, b in zip(part[:top], part[1:top + 1])]
                    out.append((part[1], max(steps), round(top / 44.1, 1)))
                i += 1500
            i += 1
        return out
    starts = note_starts(recorded("gate:1=100 wait:150 gate:1=100 wait:150 gate:1=100 wait:200"))
    check(len(starts) == 3 and all(a < 300 and b < 300 and 5 < ms < 12 for a, b, ms in starts),
          f"attack 10 ms: each note rises from 0 (first step, largest step, ms: {starts})")
    st = load(1)
    moved = [voice1(last(f"cv:3={cv} wait:300")).get("start") for cv in (0, 2000)]
    check(st.get("preset_now") == "ROUTED" and moved[0] == 0 and (moved[1] or 0) > 100000, f"a preset's route moves Start ({moved})")
    starts = note_starts(recorded("cv:3=600 wait:200 gate:1=100 wait:150 cv:3=1200 wait:200 gate:1=100 wait:200"))
    check(len(starts) == 2 and all(a < 300 and b < 300 and 5 < ms < 12 for a, b, ms in starts),
          f"the same right after Start was moved, the sound a card read late ({starts})")
    r.do("cv:3=2000 wait:300")
    st = load(0)
    check(st.get("preset_now") == "PLAIN" and voice1(st).get("start") == 0, f"the next preset has its own Start ({voice1(st).get('start')})")
    matrix_set(r, 3, "Voice 1", "V1 Start", 100)
    a = voice1(last("wait:300")).get("start")
    matrix_set(r, 3, "None")
    b = voice1(last("wait:300")).get("start")
    check((a or 0) > 100000 and b == 0, f"and in the CV Matrix: with the route {a}, without it {b}")
    r.do("cv:3=off")
    # a pulse shorter than the fade of a retrigger, on a voice that sounds
    load(2)
    long = adsr(last("gate:1=200 wait:50"))
    after = adsr(last("wait:800 gate:1=200 wait:50 gate:1=4 wait:1000"))
    short = adsr(last("gate:1=3 wait:1000"))
    check(long not in (0, None) and after == 0 and short == 0, f"a 4 ms trigger on a sounding voice: its note ends ({long}, {after}); from silence too ({short})")
    x = recorded("gate:1=3 wait:300")
    check(max(x, default=0) > 200, f"a 3 ms trigger is heard ({max(x, default=0)})")
    r.finish()


@phase("48")
def direction_phase(sim):
    """what the code review of 2026-12-23 found (its own cards)"""
    print("== 48: a CV on Speed, at 0 % and turning a sound round; the Delay starts empty; slices only when needed; "
          "600 sounds; no CONFIG.JSN")
    def card(name, slot, presets, files):
        d, img = os.path.join(OUT, "card-" + name), os.path.join(OUT, name + ".img")
        shutil.rmtree(d, ignore_errors=True)
        shutil.copytree(os.path.join(HERE, "ci-card"), d, ignore=shutil.ignore_patterns("README.md"))
        path = os.path.join(d, "CONFIG.JSN")
        cfg = json.load(open(path))
        cfg["settings"].update(preset=presets[0]["presetName"], bank="DEFAULT")
        cfg["slots"][0].update(name=slot, file=f"/USR/{slot}.RAW")
        with open(path, "w") as f:
            json.dump(cfg, f)
        for sub in ("USR", "BANKS"):
            os.makedirs(os.path.join(d, sub), exist_ok=True)
        for rel, data in files.items():
            with open(os.path.join(d, "USR", rel), "wb") as f:
                f.write(data)
        with open(os.path.join(d, "BANKS", "DEFAULT.JSN"), "w") as f:
            json.dump({"bank": presets}, f)
        compare.make_card(sim, d, img)
        return img

    voice = {"volume": "100", "adsr_attack": "1", "adsr_decay": "10", "adsr_sustain": "100", "adsr_release": "5",
             "playback_speed": "16384", "pbs_state": "1"}
    back, half = {"playback_speed": "-16384", "pbs_state": "0"}, {"playback_speed": "8192"}
    echo = {"delay_is_active": "1", "delay_time": "500", "delay_feedback": "90", "delay_volume": "100", "delay_mode": "0", "delay_pan": "64"}

    def preset(name, v=None, speed=None, fx=None):
        m = [{"amount": "0", "destination": "0"} for _ in range(8)]
        if speed is not None:
            m[2] = {"amount": str(speed), "destination": "4"}            # CV 3 to V1 Speed
        return {"presetName": name, "paramData": {"voiceParameters": [dict(voice, **(v or {})), {}],
                                                  "modMatrixParameters": m, "effectsParameters": fx or {}}}
    names = ["BACK0", "HALF0", "CV", "ECHO", "SLICE", "MO", "MO0"]
    mo = {"pitch": "24", "macro_osc": {"source": "1", "model": "8", "harmonics": "0", "timbre": "0", "morph": "0", "decay": "100"}}
    # a second at 441 Hz, a second at 1764 Hz: which end a sound starts at is heard
    img = card("48-speed", "TWO", [preset("BACK0", back, 0), preset("HALF0", half, 0), preset("CV", None, 100),
                                   preset("ECHO", {"delay_send": "100"}, None, echo), preset("SLICE", {"play_state_mode": "3", "play_state_loop_end": "800"}),
                                   preset("MO", dict(half, **mo)), preset("MO0", dict(half, **mo), 0)],
               {"TWO.RAW": tone_raw(441, 1) + tone_raw(1764, 1),
                "TWO.JSN": json.dumps({"id": "TWO", "edit": {"start": 0, "end": 88200, "slices": [44100]}}).encode()})
    r = Run(sim, img, "48-speed", no_wifi=True)
    r.do("wait:1500 idle")
    load = lambda n: (load_now(r, f"tab:preset idle press idle press idle fwd:{names.index(n)} idle press wait:300"), r.do("tab:main wait:300"))

    def note():
        """Hz of what 350 ms of gate play, per 50 ms"""
        res = r.do("rec:400 gate:1=350 audio wait:150")
        return [w[4] if w[1] > 1000 else 0 for w in (res.audio[-1][2] if res and res.audio else [])[1:7]]
    near = lambda x, hz: len(x) == 6 and all(abs(v - hz) <= 0.06 * hz + 10 for v in x)
    load("BACK0")
    got = [note() for _ in range(3)]
    check(all(near(x, 1764) for x in got), f"a Speed row at 0 % leaves a backwards sound backwards, note after note ({got})")
    load("HALF0")
    x = note()
    check(near(x, 220), f"and half speed half ({x})")
    load("CV")
    got = []
    for cv in (4000, 0, 4000, 0):
        r.do(f"cv:3={cv} wait:200")
        got.append(note())
    check(near(got[0], 441 * 0.953) and near(got[2], 441 * 0.953) and near(got[1], 1764) and near(got[3], 1764),
          f"a CV on Speed turns the sound round: whole notes from the first one on ({got})")
    matrix_set(r, 3, "None")
    x = [note(), note()]
    check(near(x[0], 441) and near(x[1], 441), f"its row removed: forwards again, though the CV is low ({x})")
    r.do("cv:3=off")

    load("ECHO")
    peaks = lambda cmd: [w[3] for w in (lambda res: res.audio[-1][2] if res and res.audio else [])(r.do(cmd + " audio"))]
    on = peaks("rec:1500 gate:1=150")
    r.do("tab:play idle fwd:2 press idle press idle press idle gate:1=300 fwd:1 wait:300")     # Effects > Delay > off
    off = peaks("rec:300")
    again = peaks("rec:1800 fwd:1")
    fresh = peaks("rec:1200 gate:1=100")
    check(max(on[11:14], default=0) > 3000 and max(off, default=1) < 50 and len(again) > 30 and max(again) < 50,
          f"the Delay switched on again: none of its old echoes (echo {max(on[11:14], default=0)}, off {max(off, default=-1)}, on {max(again, default=-1)})")
    check(max(fresh[11:14], default=0) > 3000, f"and new ones as before ({max(fresh[11:14], default=0)})")
    r.do("press idle long idle long idle long idle tab:main idle")

    read = "the starts of its 2 slices read"
    before = r.logged(read)
    load("SLICE")
    got = [note(), note(), note()]
    check(not before and r.logged(read) and near(got[0], 441) and near(got[1], 1764) and near(got[2], 441),
          f"the slices are read when a voice goes to Slice mode, not before ({before}), and play in turn ({got})")
    got = []
    for name in ("MO", "MO0"):
        load(name)
        got.append(round(sum(note()) / 6))          # (low: counted over the whole note)
    check(got[0] > 50 and abs(got[1] - got[0]) <= 0.15 * got[0], f"the Macro Osc at half speed: with a Speed row at 0 % at the same pitch ({got})")
    r.finish()

    # a card with very many sounds, then without its settings
    n = 600
    img = card("48-many", "SOUND_0003", [preset("PLAIN")],
               {f"SOUND_{i:04d}{'_WITH_A_LONG_NAME' if i % 2 else ''}.RAW": b"\0" * 64 for i in range(n)})
    r = Run(sim, img, "48-many", no_wifi=True)
    browser = lambda cmd: ((lambda s: s[-1] if s else {})((r.do(cmd + " state") or th.Result("")).states).get("browser") or {})
    r.do("wait:1500 idle")
    open_sounds(r, 1, "user")
    b = browser("bwd:1 wait:300")
    check(b.get("count") == n and b.get("index") == n - 1 and str(b.get("name")).startswith("SOUND_0599"), f"{n} sounds in the User list ({b})")
    b = browser("long idle long idle long idle tab:rec idle bwd:1 press wait:1500")
    check(b.get("count") == n + 2, f"and in Rec > Edit ({b})")
    r.do("long idle long idle long idle tab:main idle")

    menu = lambda cmd: (lambda s: s[-1] if s else {})((r.do(cmd + " state") or th.Result("")).states).get("menu_name")
    r.do("tab:more idle press idle long idle tab:main idle mv:/CONFIG.JSN=/CONFIG.OLD")
    got = [menu("tab:play idle press idle fwd:9 press idle press bwd:9 press idle fwd:1 press idle"), menu("long idle"), menu("tab:main idle"),
           menu("tab:more idle press idle"), menu("fwd:1 bwd:1 long idle"), menu("press idle"), menu("press idle")]
    check(got == ["slot_typeselect", "macro_osc", "main", "settings", "more", "settings", "more"],
          f"CONFIG.JSN gone: Sound and Settings open and close ({got})")
    r.do("tab:main idle mv:/CONFIG.OLD=/CONFIG.JSN")
    got = [menu("tab:more idle press idle"), menu("press idle"), menu("long idle"), menu("long idle")]
    check(got[0] == "settings" and got[1] != "settings" and got[2:] == ["settings", "more"], f"and with it again as before ({got})")
    r.finish()


def scatter_file(img, folder, name, ext):
    """turns the order of a file's clusters on a card image round (FAT16 or FAT32), so that no two of
    them lie in a row: a badly fragmented file; its number of clusters"""
    with open(img, "r+b") as f:
        boot = f.read(512)
        u16, u32 = (lambda i: struct.unpack_from("<H", boot, i)[0]), (lambda i: struct.unpack_from("<I", boot, i)[0])
        per, reserved, fats, small = boot[13], u16(14), boot[16], u16(22) != 0      # small: FAT16
        fat_len, root_len = u16(22) or u32(36), (u16(17) * 32 + 511) // 512
        size, root_at = per * 512, (reserved + fats * fat_len) * 512
        at = lambda c: root_at + root_len * 512 + (c - 2) * size
        f.seek(reserved * 512)
        fat = bytearray(f.read(fat_len * 512))
        code, width, end = ("<H", 2, 0xFFF8) if small else ("<I", 4, 0x0FFFFFF8)

        def chain(c):
            out = []
            while 2 <= c < end:
                out.append(c)
                c = struct.unpack_from(code, fat, c * width)[0] & 0x0FFFFFFF
            return out

        def entry(places, short):               # places: (byte in the image, length) of the folder
            for p, length in places:
                f.seek(p)
                data = f.read(length)
                for i in range(0, length, 32):
                    if data[i:i + 11] == short and data[i + 11] != 0x0F:
                        return p + i, struct.unpack_from("<H", data, i + 20)[0] << 16 | struct.unpack_from("<H", data, i + 26)[0]
            raise KeyError(short)
        clusters = lambda c: [(at(x), size) for x in chain(c)]
        root = [(root_at, root_len * 512)] if small else clusters(u32(44))
        where, first = entry(clusters(entry(root, folder.ljust(11).encode())[1]), (name.ljust(8) + ext).encode())
        old = chain(first)
        blocks = []
        for c in old:
            f.seek(at(c))
            blocks.append(f.read(size))
        new = old[::-1]
        for i, c in enumerate(new):
            struct.pack_into(code, fat, c * width, new[i + 1] if i + 1 < len(new) else end | 7)
            f.seek(at(c))
            f.write(blocks[i])
        for k in range(fats):
            f.seek((reserved + k * fat_len) * 512)
            f.write(fat)
        f.seek(where + 20)
        f.write(struct.pack("<H", new[0] >> 16))
        f.seek(where + 26)
        f.write(struct.pack("<H", new[0] & 0xFFFF))
        return len(old)


@phase("49")
def refused_save_phase(sim):
    """saves the card refuses, names given up, and a sound in very many pieces (its own card)"""
    print("== 49: what the card does not take is said; New given up; a sound in 300 pieces")
    d, img = os.path.join(OUT, "card-49"), os.path.join(OUT, "49.img")
    shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "ci-card"), d, ignore=shutil.ignore_patterns("README.md"))
    path = os.path.join(d, "CONFIG.JSN")
    cfg = json.load(open(path))
    cfg["settings"].update(preset="ONE", bank="DEFAULT")
    cfg["slots"][0].update(name="LONG", file="/USR/LONG.RAW")
    json.dump(cfg, open(path, "w"))
    os.makedirs(os.path.join(d, "BANKS"), exist_ok=True)
    os.makedirs(os.path.join(d, "USR"), exist_ok=True)
    voice = {"volume": "100", "adsr_attack": "1", "adsr_decay": "10", "adsr_sustain": "100", "adsr_release": "5", "play_state_loop_end": "800"}
    none = [{"amount": "0", "destination": "0"} for _ in range(8)]
    bank = [{"presetName": n, "paramData": {"voiceParameters": [dict(voice, play_state_start=st), {}], "modMatrixParameters": none}}
            for n, st in (("ONE", "0"), ("LATE", "640"))]
    json.dump({"bank": bank}, open(os.path.join(d, "BANKS", "DEFAULT.JSN"), "w"))
    with open(os.path.join(d, "USR", "LONG.RAW"), "wb") as f:       # 14 s: 441 Hz, from 9 s on 1764 Hz
        f.write(tone_raw(441, 9) + tone_raw(1764, 5))
    json.dump({"id": "LONG"}, open(os.path.join(d, "USR", "LONG.JSN"), "w"))
    # a folder where a save would write its new file, with something in it: that save fails
    for blocked in ("BANKS/NO.JSN.NEW", "USR/LONG.JSN.NEW", "BLOCK"):
        os.makedirs(os.path.join(d, blocked))
        open(os.path.join(d, blocked, "X"), "w").write("x")
    compare.make_card(sim, d, img)
    pieces = scatter_file(img, "USR", "LONG", "RAW")
    r = Run(sim, img, "49-refused", no_wifi=True)
    last = lambda cmd: ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    said = lambda st: (st.get("browser") or {}).get("name")

    def note():
        res = r.do("rec:400 gate:1=350 audio wait:150")
        return [w[4] if w[1] > 1000 else 0 for w in (res.audio[-1][2] if res and res.audio else [])[1:7]]
    near = lambda x, hz: len(x) == 6 and all(abs(v - hz) <= 0.06 * hz + 10 for v in x)
    r.do("wait:1500 idle")
    a = note()
    load_now(r, "tab:preset idle press idle press idle fwd:1 idle press wait:300")
    b = note()
    check(pieces > 250 and near(a, 441) and near(b, 1764), f"a sound in {pieces} pieces plays, from its start and from 11 s on ({a}, {b})")
    check(r.logged("no fast seek"), "without the fast seek, whose table is too short for it")

    # New given up, by Cancel and by a long press; then a preset saved after all
    got = [last("tab:preset idle press idle press idle long idle fwd:2 press idle").get("menu_name")]
    got.append(last("long idle").get("menu_name"))
    for _ in range(3):
        got += [last("fwd:2 press idle").get("menu_name"), last("key:cancel idle").get("menu_name")]
    want = ["preset_new", "preset_p"] * 4
    check(got == want, f"Preset > New given up, again and again ({got})")
    st = last("fwd:2 press idle type:newone key:save wait:500")
    check(st.get("menu_name") == "preset_p" and st.get("preset_now") == "newone", f"and then saved ({st.get('menu_name')}, {st.get('preset_now')})")
    got = [last("long idle long idle tab:preset idle fwd:1 press idle fwd:1 press idle").get("menu_name"), last("long idle").get("menu_name"),
           last("fwd:1 press idle").get("menu_name"), last("key:cancel idle").get("menu_name"),
           last("fwd:1 press idle type:no key:save wait:500").get("menu_name")]
    check(got == ["preset_bank_new", "preset_b"] * 2 + ["preset_bank_new"] and r.logged("no.JSN: not written"),
          f"Banks > New: a bank the card does not take is not left as made ({got})")
    r.do("long idle long idle long idle tab:main idle")

    # the markers; then CONFIG.JSN
    r.do("tab:rec idle bwd:1 press idle")
    browse_to(r, "", "LONG")
    r.do("press wait:1500 idle fwd:10 idle press fwd:1 press wait:500 long idle long idle long idle tab:main idle")
    check(r.logged("LONG.JSN: not saved"), "Rec > Edit: the markers are not saved, which is noticed")
    load_now(r, "mv:/BLOCK=/CONFIG.JSN.NEW tab:preset idle press idle press idle press wait:300")
    st = last("")
    check(st.get("preset_now") == "ONE" and said(st) == "Loaded, but not for the next start", f"a preset loaded, CONFIG.JSN refused: said ({said(st)})")
    got = [last("press idle long idle long idle long idle tab:more idle press idle").get("menu_name"), last("long idle").get("menu_name"), last("press idle").get("menu_name")]
    check(got == ["settings", "settings", "more"] and r.logged("CONFIG.JSN NOT updated"), f"Settings left: they are not saved, said before More ({got})")
    got = [last("mv:/CONFIG.JSN.NEW=/BLOCK press idle").get("menu_name"), last("long idle").get("menu_name")]
    check(got == ["settings", "more"] and r.logged("CONFIG.JSN written"), f"and with room again: saved ({got})")
    r.finish()


@phase("50")
def voice_sound_phase(sim):
    """a voice's sound chosen on its own page (its own card)"""
    print("== 50: Voice > Sound: the lists opened from the voice's page and back to it")
    d, img = os.path.join(OUT, "card-50"), os.path.join(OUT, "50.img")
    shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "ci-card"), d, ignore=shutil.ignore_patterns("README.md"))
    path = os.path.join(d, "CONFIG.JSN")
    cfg = json.load(open(path))
    cfg["settings"].update(preset="ONE", bank="DEFAULT")
    for i in (0, 1):
        cfg["slots"][i].update(name="AAA", file="/USR/AAA.RAW")
    json.dump(cfg, open(path, "w"))
    os.makedirs(os.path.join(d, "BANKS"), exist_ok=True)
    os.makedirs(os.path.join(d, "USR"), exist_ok=True)
    voice = {"volume": "100", "adsr_attack": "1", "adsr_decay": "10", "adsr_sustain": "100", "adsr_release": "5", "play_state_loop_end": "800"}
    bank = [{"presetName": "ONE", "paramData": {"voiceParameters": [voice, voice]}}]
    json.dump({"bank": bank}, open(os.path.join(d, "BANKS", "DEFAULT.JSN"), "w"))
    for n, hz in (("AAA", 441), ("BBB", 1764)):
        open(os.path.join(d, "USR", n + ".RAW"), "wb").write(tone_raw(hz, 2))
        json.dump({"id": n}, open(os.path.join(d, "USR", n + ".JSN"), "w"))
    compare.make_card(sim, d, img)
    r = Run(sim, img, "50-voice-sound", no_wifi=True)

    def at(cmd):
        """the page, the list's entry, the slots' sounds, after cmd"""
        st = ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
        return st.get("menu_name"), (st.get("browser") or {}).get("name"), [x.get("name") for x in st.get("slots", [])], st

    def note(v):
        res = r.do(f"rec:400 gate:{v}=350 audio wait:150")
        w = sorted(x[4] for x in (res.audio[-1][2] if res and res.audio else [])[1:7])
        return w[len(w) // 2] if w else 0
    r.do("wait:1500 idle")
    was = note(1)
    kind, first, chosen = (at("tab:play idle press idle fwd:9 press idle press bwd:9 press idle fwd:1 press idle"), at("press wait:500"), at("fwd:1 press wait:500"))
    now = note(1)
    check(kind[0] == "slot_typeselect" and first[:2] == ("slot_user", "AAA"),
          f"Voice 1 > Sound: Freesound or My sounds, then the list on its sound ({kind[0]}, {first[:2]})")
    check(chosen[0] == "macro_osc" and chosen[2] == ["BBB", "AAA"] and abs(was - 441) < 40 and abs(now - 1764) < 110,
          f"one chosen: back on its Source page, and played at once ({chosen[0]}, {chosen[2]}, {was} -> {now} Hz)")
    left = [at("press idle")[0], at("long idle")[0], at("press idle")[0], at("press wait:500")[0]]
    gone = at("bwd:1 long idle")
    check(left == ["slot_typeselect", "macro_osc", "slot_typeselect", "slot_user"] and gone[0] == "macro_osc" and gone[2] == ["BBB", "AAA"],
          f"left by a long press: the page again, the sound as it was ({left}, {gone[0]}, {gone[2]})")

    # voice 2 on the Macro Osc: a sound chosen on its page is heard
    r.do("tab:play idle fwd:1 press idle fwd:9 press idle press fwd:1 press idle long idle")
    osc = at("")[3].get("voices", [{}, {}])[1].get("engine")
    st = at("press idle press bwd:9 press idle fwd:1 press idle press wait:500 fwd:1 press wait:500")
    eng = st[3].get("voices", [{}, {}])[1].get("engine")
    hz = note(2)
    check(osc == "Macro Osc" and eng == "Sampler" and st[0] == "macro_osc" and st[2] == ["BBB", "BBB"] and abs(hz - 1764) < 110,
          f"a Macro Osc voice plays the sound chosen on its page ({osc} -> {eng}, {st[2]}, {hz} Hz)")

    # a Freesound sound, decoded first; then Sound opens on Freesound
    lst = at("tab:play idle press idle fwd:9 press idle press bwd:9 press idle fwd:1 press idle bwd:1 press wait:800")
    r.do("press wait:300")
    back = wait_menu(r, "macro_osc", 30)
    st = at("wait:300")
    again = at("press idle press wait:800")
    check(lst[0] == "slot_filebrowser" and back and st[2][0] == lst[1] and again[:2] == ("slot_filebrowser", lst[1]),
          f"a Freesound sound, decoded, then the voice's page; Sound opens on it again ({lst[:2]}, {st[2]}, {again[:2]})")
    tabs = [at("tab:play idle tab:main idle fwd:5 press idle")[0], at("tab:play idle tab:main idle fwd:6 press idle")[0]]
    check(tabs == ["more", "play"], f"the main menu has six tabs, without Sound ({tabs})")
    r.finish()


@phase("51")
def tempo_phase(sim):
    """the tempo: BPM, tapped, from a clock at a CV jack; the Delay in notes (its own card)"""
    print("== 51: Play > Tempo: BPM, Tap, a clock at CV 4; the Delay's Time in notes; presets")
    d, img = os.path.join(OUT, "card-51"), os.path.join(OUT, "51.img")
    shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "ci-card"), d, ignore=shutil.ignore_patterns("README.md"))
    path = os.path.join(d, "CONFIG.JSN")
    cfg = json.load(open(path))
    cfg["settings"].update(preset="ONE", bank="DEFAULT")
    cfg["slots"][0].update(name="AAA", file="/USR/AAA.RAW")
    json.dump(cfg, open(path, "w"))
    os.makedirs(os.path.join(d, "BANKS"), exist_ok=True)
    os.makedirs(os.path.join(d, "USR"), exist_ok=True)
    open(os.path.join(d, "USR", "AAA.RAW"), "wb").write(tone_raw(441, 2))
    voice = {"volume": "100", "adsr_attack": "1", "adsr_decay": "10", "adsr_sustain": "100", "adsr_release": "5",
             "play_state_loop_end": "800", "delay_send": "100"}
    echo = {"delay_is_active": "1", "delay_time": "300", "delay_feedback": "0", "delay_volume": "100"}
    bank = [{"presetName": n, "paramData": {"voiceParameters": [voice, voice], "effectsParameters": dict(echo, **more)}}
            for n, more in (("ONE", {}), ("TWO", {"delay_note": "8", "tempo_bpm": "90"}))]
    json.dump({"bank": bank}, open(os.path.join(d, "BANKS", "DEFAULT.JSN"), "w"))
    compare.make_card(sim, d, img)
    r = Run(sim, img, "51-tempo", no_wifi=True)
    BACK = "long idle long idle long idle"
    TEMPO, DELAY = "tab:play idle fwd:3 press idle", "tab:play idle fwd:2 press idle press idle"

    def tempo(cmd):
        st = ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
        return dict(st.get("tempo") or {}, page=st.get("menu_name"))

    def echo_ms():
        """when the echo of a 100 ms note begins, to 50 ms"""
        res = r.do("wait:1500 rec:1500 gate:1=100 audio")
        w = [x[1] for x in (res.audio[-1][2] if res and res.audio else [])]
        first = next((i for i, v in enumerate(w) if v > 1000), None)
        return None if first is None else next(((i - first) * 50 for i in range(first + 3, len(w)) if w[i] > 1000), None)
    r.do("wait:1500 idle")
    t0, e0 = tempo(""), echo_ms()
    check(t0.get("menu_bpm") == 120 and t0.get("clock") == -1 and t0.get("delay_note") == "Off" and e0 in (250, 300, 350),
          f"an older preset: 120 BPM, the Delay's Time in ms as it was ({t0}, echo after {e0} ms)")
    t1 = tempo(f"{TEMPO} press fwd:5 press idle")
    r.do(BACK)
    t2 = tempo(f"{DELAY} fwd:3 press fwd:9 press idle")
    r.do(BACK)
    e1 = echo_ms()
    r.do(f"{TEMPO} press bwd:65 press idle {BACK}")
    t3, e2 = tempo(""), echo_ms()
    check(t1.get("page") == "tempo" and t1.get("menu_bpm") == 125 and t2.get("delay_note") == "1/4" and e1 in (450, 500),
          f"125 BPM, Note 1/4: echoes after 480 ms ({t1}, {t2.get('delay_note')}, {e1} ms)")
    check(isinstance(t3.get("menu_bpm"), int) and t3["menu_bpm"] < 125 and e2 is not None
          and abs(e2 - 60000 / t3["menu_bpm"]) <= 55, f"slower: later by the same ({t3.get('menu_bpm')} BPM, {e2} ms)")
    # Tap: 9 presses, the time between them from the module's own clock (a press takes a while itself)
    up = lambda st: (st.get("info") or {}).get("uptime_ms", 0)
    r.do(f"{TEMPO} fwd:1")
    res = r.do("press state wait:200 " + "press wait:200 " * 7 + "press state")
    sts = res.states if res else []
    taps = 60000 * 8 / max(up(sts[-1]) - up(sts[0]), 1) if len(sts) == 2 else 0
    t4 = tempo("")
    check(t4.get("page") == "tempo" and abs(t4.get("menu_bpm", 0) - taps) < 0.08 * taps,
          f"tapped: {t4.get('menu_bpm')} BPM (by the clock about {taps:.0f})")

    # a clock at CV 4, one pulse a beat, a little over 400 ms apart
    r.do(BACK)
    routed = matrix_set(r, 4, "Tempo", "Tempo Clock")
    t5 = tempo(f"{TEMPO} fwd:2 press fwd:1 press bwd:2 press idle")      # (a press on Clock does nothing), Pulses a Beat 1
    t6 = tempo("cv:4=4095 wait:50 cv:4=2048 wait:350 " * 10)
    r.do("cv:4=2048")
    t7 = tempo("wait:3500")
    r.do(BACK)
    e3 = echo_ms()
    check(routed and t5.get("clock") == 0 and t5.get("bpm") == t4.get("menu_bpm"), f"no pulse yet: the menu's tempo ({t5})")
    check(t6.get("clock") == 1 and 120 <= t6.get("bpm", 0) <= 152, f"a clock at CV 4 is followed ({t6})")
    check(t7.get("clock") == 0 and abs(t7.get("bpm", 0) - t6.get("bpm", 0)) < 3 and e3 is not None
          and abs(e3 - 60000 / t7["bpm"]) <= 55, f"stopped: its last tempo stays, in the Delay too ({t7}, {e3} ms)")
    r.do("tab:preset idle press idle fwd:2 press idle type:three key:save wait:500 long idle long idle")
    load_now(r, "tab:preset idle press idle press idle fwd:1 idle press wait:500")
    t8 = tempo("tab:main idle")
    r.finish()
    r = Run(sim, img, "51-again", no_wifi=True)
    t9 = tempo("wait:1500 idle")
    load_now(r, "tab:preset idle press idle press idle fwd:2 idle press wait:500")
    t10 = tempo("tab:main idle")
    t11 = tempo("cv:4=4095 wait:50 cv:4=2048 wait:350 " * 6)
    r.finish()
    check(t8.get("menu_bpm") == 90 and t8.get("delay_note") == "1/8 dotted", f"a preset brings its BPM and Note ({t8})")
    check(t8.get("clock") == -1 and t9.get("menu_bpm") == 90 and t9.get("clock") == -1,
          f"after a restart: the preset's BPM; it has no clock ({t9})")
    check(t10.get("menu_bpm") == t4.get("menu_bpm") and t10.get("delay_note") == "1/4" and t10.get("clock") == 0,
          f"and what was saved, the clock's jack too ({t10})")
    check(t11.get("clock") == 1 and 120 <= t11.get("bpm", 0) <= 152, f"followed again: Pulses a Beat was kept ({t11})")


def lfo_rows(*lfo):
    """a preset's matrix: the CVs on nothing, the LFOs' (amount, destination)"""
    return [{"amount": "0", "destination": "0"}] * 8 + [{"amount": str(a), "destination": str(t)} for a, t in lfo]


def lfo_card(sim, n, bank, voices=(), tone=0):
    """a card with (name, matrix, LFOs or a dict of paramData) as its presets; voice 1 a constant sound, voice 2 the Macro Osc, or a preset's own voices
    (tone: voice 1 that many Hz, as loud, for what a constant does not show)"""
    d, img = os.path.join(OUT, f"card-{n}"), os.path.join(OUT, f"{n}.img")
    shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "ci-card"), d, ignore=shutil.ignore_patterns("README.md"))
    path = os.path.join(d, "CONFIG.JSN")
    cfg = json.load(open(path))
    cfg["settings"].update(preset="OLD", bank="DEFAULT")
    cfg["slots"][0].update(name="LEVEL", file="/USR/LEVEL.RAW")
    json.dump(cfg, open(path, "w"))
    for sub in ("USR", "BANKS"):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
    with open(os.path.join(d, "USR", "LEVEL.RAW"), "wb") as f:      # a constant: the level heard is the volume
        if tone:
            f.write(b"".join(struct.pack("<hh", v, v) for v in (round(8000 * math.sqrt(2) * math.sin(2 * math.pi * tone * k / 44100)) for k in range(88200))))
        else:
            f.write(struct.pack("<hh", 8000, 8000) * 88200)
    voice = {"volume": "100", "adsr_attack": "1", "adsr_sustain": "100", "adsr_release": "5", "play_state_mode": "1",
             "play_state_loop_end": "800"}
    macro = {"volume": "100", "adsr_sustain": "100", "macro_osc": {"source": "1", "model": "0"}}
    with open(os.path.join(d, "BANKS", "DEFAULT.JSN"), "w") as f:
        json.dump({"bank": [{"presetName": name, "paramData": dict({"voiceParameters": list((voices[k] if k < len(voices) else None) or (voice, macro)), "modMatrixParameters": m,
                                                                 "effectsParameters": {"tempo_bpm": "120"}}, **(l if isinstance(l, dict) else {"lfos": l} if l else {}))}
                            for k, (name, m, l) in enumerate(bank)]}, f)
    compare.make_card(sim, d, img)
    return img


@phase("52")
def lfo_phase(sim):
    """the LFOs: their pages, the CV Matrix, what they do to a constant sound (its own card)"""
    print("== 52: Play > LFOs: shapes, ranges, Hz and the clock, a trigger's restart, the CV Matrix; presets")
    rows, lfo = lfo_rows, lambda **kw: {k: str(v) for k, v in kw.items()}
    VOL, PITCH2 = 1, 19                                             # matrix_param_t's numbers
    bank = [("OLD", rows(), None),
            ("UP", rows((-50, VOL)), [lfo(shape=4, unipolar=1, hz100=200)]),
            ("CLOCK", rows((-50, VOL)), [lfo(shape=4, unipolar=1, clocked=1, div=3)]),
            ("PITCH", rows((0, 0), (100, PITCH2)), [lfo(), lfo(shape=4, hz100=100)]),
            ("NEW", rows((0, 0), (1, PITCH2)), None),                # (the LFOs as new, 2 moves something)
            ("PHASE", rows((1, PITCH2), (1, PITCH2)), [lfo(shape=2, hz100=20), lfo(shape=2, hz100=20, phase=90)]),       # (one on nothing stands still)
            ("LAST", rows(*[(0, 0)] * 7, (-50, VOL)), [lfo()] * 7 + [lfo(shape=4, unipolar=1, hz100=200)])]
    img = lfo_card(sim, 52, bank)
    r = Run(sim, img, "52-lfo", no_wifi=True)
    BACK = "long wait:300 long wait:300 long wait:300 tab:main idle"     # (the matrix page is not still)
    PAGE = "tab:play idle fwd:4 press idle {}press idle"
    state = lambda cmd="": ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    load = lambda n: (load_now(r, f"gate:1=off gate:2=off tab:preset idle press idle press idle fwd:{n} idle press wait:600"), state("tab:main idle"))[1]

    def levels(ms=2000):
        """voice 1's level each 50 ms, as parts of the first preset's; how often it goes up"""
        res = r.do(f"gate:1=off wait:100 gate:1=on wait:200 rec:{ms} audio gate:1=off")
        w = [x[1] / full[0] for x in (res.audio[-1][2] if res and res.audio else [])]
        ups = sum(a < 0.75 <= b for a, b in zip(w, w[1:]))
        return (round(min(w), 2), round(max(w), 2), ups) if w else (0, 0, 0)
    full = [1.0]
    r.do("wait:1500 idle")
    st0 = state()
    lv = levels(500)
    full[0] = max(lv[1], 1)
    flat = levels(500)
    # the first one by the menus: Square, 2 Hz (a click over 1 Hz is 0.1 Hz), on V1 Volume at 50 %
    listed = matrix_set(r, 9, "Voice 1", "V1 Volume", 50)
    r.do("tab:play idle bwd:1 press wait:300 fwd:9 press wait:300 fwd:2 press idle")     # LFO 2's destination: its groups
    clock_offered = turn_to(r, "Tempo")
    r.do("long wait:300 " + BACK)
    r.do(f"{PAGE.format('')} press fwd:4 press idle fwd:4 press lfwd:10 press idle shot:{OUT}/52-lfo.png long idle shot:{OUT}/52-lfos.png {BACK}")
    st1 = state(f"tab:play idle bwd:1 press wait:300 fwd:8 wait:300 shot:{OUT}/52-matrix.png {BACK}")
    menu = levels()
    up, up_st = load(1), levels()
    clocked = (load(2), levels())[1]
    r.do("tab:play idle fwd:3 press idle press lbwd:60 press idle " + BACK)       # 60 BPM: half as fast
    slow = (state(), levels())
    slow_bpm = (slow[0].get("tempo") or {}).get("bpm", 0)
    load(3)
    notes = [((state("wait:90").get("voices") or [{}, {}])[1]).get("note") for _ in range(24)] if r.do("gate:2=on wait:200") else []
    load(4)
    # a trigger restarts it: a saw of 1 Hz (from the menus) is near its bottom right after each
    r.do(f"{PAGE.format('fwd:1 ')} press fwd:2 press idle fwd:7 press fwd:1 press idle {BACK}")
    reading = lambda st: (st.get("lfos") or [{}, {}])[1].get("reading", -1)
    begun = [reading(state(f"wait:{w} gate:1=off wait:20 gate:1=on wait:20")) for w in (130, 310, 470)]
    apart = load(5)
    apart = [[l.get("reading", 0) for l in (st.get("lfos") or [{}, {}])[:2]] for st in [apart] + [state("wait:300") for _ in range(3)]]
    last, last_st = load(6), levels()
    load(4)
    # the matrix's rows and a long list scroll, a short list does not: the bar at the right edge
    def bar(cmd):
        """top and bottom of the bar's light part, None without a bar"""
        res = r.do(f"{cmd} wait:300 shot")
        if not res or not res.shots: return None
        s = res.shots[-1][1]
        col = [s.rgb[(y * s.w + s.w - 2) * 3] for y in range(s.h)]
        light = [y for y in range(44, s.h) if 180 <= col[y] < 230]
        return (light[0], light[-1]) if light and col.count(48) > 20 else None
    bars = [bar("tab:play idle bwd:1 press"), bar("fwd:15"), bar("press fwd:2 press idle"), bar("fwd:1 press idle"), bar("fwd:12")]
    r.do(BACK)
    r.finish()
    a, b = (st0.get("lfos") or [{}, {}])[:2]
    check(a.get("shape") == "Sine" and a.get("hz100") == 100 and not a.get("unipolar") and a.get("restart") == 0 and b == dict(a, reading=b.get("reading"))
          and flat[0] > 0.97 and flat[1] < 1.03, f"an older preset: the LFOs as new, on nothing ({a}, level {flat})")
    l1 = (st1.get("lfos") or [{}])[0]
    check(listed and l1.get("shape") == "Square" and l1.get("hz100") == 200, f"set by the menus: {l1}")
    check(not clock_offered, "an LFO is not offered as the tempo's clock")
    check(abs(menu[0] - 0.5) < 0.04 and abs(menu[1] - 1.5) < 0.05 and menu[2] in (3, 4, 5),
          f"bipolar, 50 % on Volume at 100 %: down to 50 and up to 150 %, twice a second ({menu})")
    check(abs(up_st[0] - 0.5) < 0.04 and abs(up_st[1] - 1) < 0.04 and up_st[2] in (3, 4, 5),
          f"unipolar at -50 %: from full down to a half ({up_st})")
    check(clocked[2] in (7, 8, 9), f"by the clock, x2 at 120 BPM: 4 a second ({clocked})")
    check(40 < slow_bpm < 119 and abs(slow[1][2] - 2 * slow_bpm / 60 * 2) <= 1.5, f"slower with the tempo ({slow_bpm} BPM: {slow[1]})")
    notes = [n for n in notes if n is not None]
    check(notes and abs(max(notes) - min(notes) - 24) < 0.6, f"on V2 Pitch at 100 %: an octave up and down ({sorted({round(n, 1) for n in notes})[:1]} to {round(max(notes or [0]), 1)})")
    check(all(0 <= v < 300 for v in begun), f"a trigger begins the cycle ({begun})")
    # (a saw's jump takes about 2 ms, LFO_GLIDE: a reading in it says nothing of the phase; one of the four at most)
    steady = [(x, y) for x, y in apart if (x + 1044) % 4095 >= 80 and (y - 1004) % 4095 >= 80]
    check(len(steady) >= 3 and all(abs((y - x) % 4095 - 1024) < 60 for x, y in steady), f"Phase 90: a quarter of the cycle ahead of the other one ({apart})")
    check(len(last.get("lfos") or []) == 8 and abs(last_st[0] - 0.5) < 0.04 and abs(last_st[1] - 1) < 0.04 and last_st[2] in (3, 4, 5),
          f"the eighth LFO, from a preset, on Volume ({last_st})")
    check(bars[0] and bars[1] and bars[1][0] > bars[0][0] + 40 and bars[1][1] > bars[0][1] + 40, f"the matrix: a bar shows where its rows are ({bars[:2]})")
    check(bars[2] is None and bars[3] and bars[4] and bars[3] != bars[4], f"a long list has a bar, the short one of the groups none ({bars[2:]})")



@phase("53")
def lfo_trigger_phase(sim):
    """the matrix's V1 and V2 Trigger, by LFOs and by a CV (its own card)"""
    print("== 53: LFOs and a CV that trigger a voice: Width, Probability, two that restart one another")
    rows, lfo = lfo_rows, lambda **kw: {k: str(v) for k, v in kw.items()}
    TRIG1 = 64                                                      # matrix_param_t's number
    bank = [("OLD", rows(), None),
            ("TRIG", rows((100, TRIG1)), [lfo(shape=4, hz100=200, width=25)]),
            ("CHANCE", rows((-60, TRIG1)), [lfo(shape=4, unipolar=0, hz100=500, probability=30)]),
            ("EACHOTHER", rows((100, TRIG1), (100, TRIG1 + 1)), [lfo(shape=4, hz100=100, restart=2), lfo(shape=4, hz100=100, restart=1)])]
    img = lfo_card(sim, 53, bank)
    r = Run(sim, img, "53-trigger", no_wifi=True)
    state = lambda cmd="": ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    # (a voice that an LFO plays keeps the main screen moving: no idle there)
    load = lambda n: (load_now(r, f"tab:preset idle press idle press idle fwd:{n} idle press wait:600", "wait:300"), r.do("tab:main wait:300"))
    r.do("wait:1500 idle gate:1=off wait:100 gate:1=on wait:200")
    res = r.do("rec:300 audio gate:1=off")
    full = [max([x[1] for x in (res.audio[-1][2] if res and res.audio else [])] or [1])]

    def notes_of(ms):
        """voice 1's notes with nothing at its trigger input, and the part of the time it sounds"""
        res = r.do(f"rec:{ms} audio")
        level = [x[1] / full[0] for x in (res.audio[-1][2] if res and res.audio else [])]
        w = [x > 0.3 for x in level]        # (RMS of 50 ms: its square is the part of them that sounds)
        return sum(b and not a for a, b in zip(w, w[1:])), round(sum(x * x for x in level) / max(len(level), 1), 2)
    load(1)
    trig = notes_of(4000)
    load(2)
    chance = notes_of(8000)
    load(3)
    each = notes_of(4000)
    load(0)
    routed = matrix_set(r, 5, "Voice 1", "V1 Trigger")
    by_cv = [(r.do(f"cv:5={v} wait:200"), notes_of(400)[1])[1] for v in (2048, 4095, 2048)]
    by_lfo = matrix_set(r, 9, "Voice 2", "V2 Trigger")
    page = state()
    r.finish()
    check(trig[0] in (7, 8, 9) and 0.2 < trig[1] < 0.36, f"Square, Width 25 on V1 Trigger: two notes a second, each a quarter of the cycle long ({trig})")
    # (a negative amount: the low part plays, so a cycle that rests sounds all through; of 40 cycles about 12
    # make a gap; 2 or fewer once in 10000 runs, which GitHub had on 2026-12-26: how often is ctest lfo's)
    check(1 <= chance[0] <= 24 and 0.65 < chance[1] < 0.995, f"Probability 30, at -60 %: turned round ({chance})")
    check(each[0] in (3, 4, 5), f"two LFOs that trigger a voice, each restarted by the other's: they do not set off one another ({each})")
    check(routed and by_cv[0] < 0.1 and by_cv[1] > 0.9 and by_cv[2] < 0.1, f"CV 5 on V1 Trigger, chosen in the menu (its amount goes to 100 %): plays while it is high ({by_cv})")
    check(by_lfo, f"V2 Trigger is offered to LFO 1 ({(page.get('lfos') or [{}])[0]})")


@phase("54")
def lfo_worm_phase(sim):
    """two LFOs that strike two WORMs many times a second (its own card)"""
    print("== 54: LFOs on V1 and V2 Trigger with a WORM on each voice: quick strikes, Loop and Once")
    lfos = [{"shape": "4", "hz100": hz, "width": "50"} for hz in ("700", "1100")]       # Square, 7 and 11 Hz
    worm = lambda mode, once: {"volume": "100", "adsr_attack": "1", "adsr_sustain": "100", "adsr_release": "200",
                               "macro_osc": {"source": "2"}, "worm": {"mode": str(mode), "x": "50", "y": "50", "z": "50", "speed": "60", "once": once}}
    # (the same cores on both voices, others, the heavy ones)
    pairs = [(0, 11, "0"), (43, 0, "0"), (56, 56, "0"), (43, 0, "1")]
    bank = [("OLD", lfo_rows(), None)] + [(f"W{k}", lfo_rows((100, 64), (100, 65)), lfos) for k in range(len(pairs))]
    img = lfo_card(sim, 54, bank, [None] + [(worm(a, o), worm(b, o)) for a, b, o in pairs])
    r = Run(sim, img, "54-worm", no_wifi=True)
    r.do("wait:1500")
    got = []
    for k in range(len(pairs)):
        load_now(r, f"tab:preset idle press idle press idle fwd:{k + 1} idle press wait:600", "wait:300")
        st = ((r.do("tab:main wait:300 state") or th.Result("")).states or [{}])[-1]
        res = r.do("rec:1500 audio")
        w = [x[3] for x in (res.audio[-1][2] if res and res.audio else [])]
        got.append(([(v.get("engine"), (v.get("worm") or {}).get("mode"), (v.get("worm") or {}).get("once")) for v in st.get("voices", [])],
                    sum(x > 300 for x in w), len(w)))
        r.do("tab:preset wait:200 tab:main wait:200")
    r.finish()
    check([g[0] for g in got] == [[("WORM", a, o), ("WORM", b, o)] for a, b, o in pairs], f"both voices are WORMs, as the presets say ({[g[0] for g in got]})")
    check(all(n > 0.7 * of > 15 for _, n, of in got), f"struck 7 and 11 times a second they go on sounding, with Once too (50 ms windows with sound: {[g[1:] for g in got]})")


@phase("63")
def scope_flat_phase(sim):
    """the play screen's live waveform after a note (its own card)"""
    print("== 63: the play screen: a Macro Osc's and a WORM's waveform is a flat line after the note")
    env = {"volume": "100", "adsr_attack": "1", "adsr_sustain": "100", "adsr_release": "20"}
    macro = dict(env, macro_osc={"source": "1", "model": "0"})
    worm = dict(env, macro_osc={"source": "2"}, worm={"mode": "0", "x": "50", "y": "50", "z": "50", "speed": "60", "once": "0"})
    img = lfo_card(sim, 63, [("OLD", lfo_rows(), None)], [(macro, worm)])
    r = Run(sim, img, "63-scope", no_wifi=True)
    r.do("wait:1000")
    load_now(r, "tab:preset idle press idle press idle press wait:600", "wait:300")
    shown = lambda cmd: [v.get("scope_shown") for v in ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1].get("voices", [])]
    start = shown("tab:main wait:800")
    held = shown("gate:1=on gate:2=on wait:1000")
    one = shown("gate:1=off wait:1000")
    after = shown("gate:2=off wait:1000")
    away = shown("gate:1=on gate:2=on wait:1000 tab:play wait:300 gate:1=off gate:2=off wait:1000 tab:main wait:1000")
    short = shown(" ".join("gate:1=60 gate:2=60 wait:110" for _ in range(8)) + " wait:1000")
    r.finish()
    check(start == [False, False] and held == [True, True], f"flat before a note, a wave while it sounds ({start}, {held})")
    check(one == [False, True] and after == [False, False], f"flat again after each voice's note ({one}, {after})")
    check(away == [False, False], f"also when the notes end while another page shows ({away})")
    check(short == [False, False], f"and after a row of short notes ({short})")


@phase("59")
def matrix_more_phase(sim):
    """the CV Matrix: a source on several destinations, several sources on one (its own card)"""
    print("== 59: the CV Matrix: one source moves several things, one thing has several sources; presets")
    VOL, TRIG1, HARM, TIMBRE = 1, 64, 39, 40                            # matrix_param_t's numbers
    lfo = lambda **kw: {k: str(v) for k, v in kw.items()}
    cv = lambda *at: [{"amount": str(a), "destination": str(d)} for a, d in at]
    more = lambda *of: {"modMatrixMore": [{"source": str(s), "amount": str(a), "destination": str(d)} for s, a, d in of]}
    level = {"volume": "100", "adsr_attack": "1", "adsr_sustain": "100", "adsr_release": "5", "play_state_mode": "1", "play_state_loop_end": "800"}
    hit = dict(level, adsr_decay="60", adsr_sustain="0")                # (a note is over long before the next)
    macro = {"volume": "100", "adsr_sustain": "100", "macro_osc": {"source": "1", "model": "0", "harmonics": "50", "timbre": "50", "morph": "50"}}
    none = cv((0, 0), (0, 0))
    # name, the sources' own rows (CV 1 on), what is beside them, voice 1, LFOs
    presets = [("OLD", [], {}, macro, None),
               ("TREM", none + cv((100, VOL)) + cv(*[(0, 0)] * 5) + cv((50, VOL)), {}, level, [lfo(shape=4, hz100=200)]),
               # two LFOs of 1 Hz, a quarter of a cycle apart, each high for half of it: they overlap
               ("STRIKE", cv(*[(0, 0)] * 8) + cv((100, TRIG1), (100, TRIG1)), {}, hit, [lfo(shape=4, hz100=100), lfo(shape=4, hz100=100, phase=90)]),
               ("FULL", none + cv((100, HARM)), more(*[(2, 10, d) for d in range(41, 41 + 16)], (4, 10, 2)), macro, None),
               ("LOUDER", none + cv(*[(0, 0)] * 6) + cv((100, VOL)), {}, level, [lfo(shape=4, hz100=200, unipolar=1)])]
    img = lfo_card(sim, 59, [(n, m, l) for n, m, _, _, l in presets], [(v, macro) for _, _, _, v, _ in presets])
    path = os.path.join(OUT, "card-59", "BANKS", "DEFAULT.JSN")
    bank = json.load(open(path))
    for p, (_, _, extra, _, _) in zip(bank["bank"], presets):
        p["paramData"].update(extra)
    json.dump(bank, open(path, "w"))
    compare.make_card(sim, os.path.join(OUT, "card-59"), img)
    r = Run(sim, img, "59-matrix", no_wifi=True)

    def state(cmd=""):
        st = ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
        # (beside what this phase is about: the older presets' envelopes on the volumes)
        if "matrix" in st: st["matrix"] = [m for m in st["matrix"] if m not in ([17, 1, 100], [18, 17, 100])]
        return st
    load = lambda n: (load_now(r, f"tab:preset idle press idle press idle fwd:{n} idle press wait:600", "wait:300"), state("tab:main wait:300"))[1]

    def plays(**cvs):
        """Harmonics and Timbre of voice 1's Macro Osc with these CVs"""
        st = state(" ".join(f"cv:{k[2:]}={v}" for k, v in cvs.items()) + " wait:200")
        m = (st.get("voices") or [{}])[0].get("macro") or {}
        return round(m.get("harmonics", -1), 2), round(m.get("timbre", -1), 2)

    def another(row, group, dest, amount=None):
        """in the CV Matrix's row (3: CV 3's own, with nothing before it): one more destination of its source"""
        r.do(f"tab:play idle bwd:1 press idle fwd:{row - 1} press idle fwd:2 press idle")
        ok = turn_to(r, "+ Another destination")
        r.do("press idle")
        ok = ok and turn_to(r, group)
        r.do("press idle")
        ok = ok and turn_to(r, dest)
        st = state("press idle")
        if amount is not None: r.do(f"bwd:1 press fwd:200 bwd:{100 - amount} press")
        return ok, (st.get("browser") or {}).get("name")

    MO = "Voice 1: Macro Osc"
    r.do("wait:1500 idle cv:3=2048 cv:4=2048 gate:1=on")
    note = lambda v: ((state(f"cv:3={v} wait:200").get("voices") or [{}])[0]).get("note") or 0
    matrix_set(r, 3, "Voice 1", "V1 Pitch", 50)
    bent = [round(note(v) - note(2048), 1) for v in (4095, 1)]
    matrix_set(r, 3, "None")
    matrix_set(r, 3, MO, "V1 Harmonics", 100)
    first = another(3, MO, "V1 Timbre", -50)
    twice = another(3, MO, "V1 Timbre")                                 # it has that already: the list stays
    r.do("long idle long idle long idle long idle")
    before = plays()
    one_cv = plays(cv3=3072)
    matrix_set(r, 5, MO, "V1 Harmonics", 50)                            # (CV 4's row: CV 3 has two)
    two = [plays(cv4=v) for v in (3072, 0, 2048)]
    st = state(f"tab:play idle bwd:1 press idle fwd:3 wait:300 shot:{OUT}/59-matrix.png")
    r.do("long idle long idle long idle tab:main idle")
    plays(cv3=3072, cv4=2048)
    # the source's own row to None: the one beside it stays, and takes its place on the page
    matrix_set(r, 3, "None")
    left = (state().get("matrix"), plays(cv3=3072))
    matrix_set(r, 3, "None")
    nothing = (state().get("matrix"), plays(cv3=3072))
    full = load(3)
    r.do("tab:play idle bwd:1 press idle fwd:2 press idle fwd:2 press idle")
    offered = turn_to(r, "+ Another destination")
    r.do("long idle long idle long idle long idle gate:1=off")

    def heard(ms):
        res = r.do(f"rec:{ms} audio")
        return [x[1] for x in (res.audio[-1][2] if res and res.audio else [])]
    r.do("cv:3=4095 gate:1=on")
    load(1)
    r.do("gate:1=off wait:50 gate:1=on wait:200")
    trem = [(max(w), min(w)) for w in (heard(1000), (r.do("cv:3=2048 wait:200"), heard(1000))[1]) if w]
    r.do("gate:1=off")
    load(4)
    r.do("gate:1=off wait:50 gate:1=on wait:200")
    louder = heard(1000)
    r.do("gate:1=off")
    load(2)
    w = heard(4000)
    top = max(w or [1])
    strikes = sum(b > 0.4 * top >= a for a, b in zip([0] + w, w))
    log = r.finish()
    check(bent == [6.0, -6.0], f"CV 3 on V1 Pitch at 50 %: half an octave up and down ({bent})")
    check(first == (True, "") and twice == (True, "V1 Timbre"), f"CV 3 gets a second destination, not the same one twice ({first}, {twice})")
    check(before == (0.5, 0.5) and one_cv == (1.0, 0.25), f"CV 3 raises Harmonics and, at -50 %, lowers Timbre ({before}, {one_cv})")
    check(two == [(1.0, 0.25), (0.5, 0.25), (1.0, 0.25)], f"CV 4 on Harmonics too: the two are added ({two})")
    want = sorted([[3, HARM, 100], [4, HARM, 50], [3, TIMBRE, -50]])
    check(sorted(st.get("matrix") or []) == want, f"the page's connections ({st.get('matrix')})")
    check(sorted(left[0] or []) == want[1:] and left[1] == (0.5, 0.25) and nothing == ([[4, HARM, 50]], (0.5, 0.5)),
          f"None takes one away, the other stays ({left}, {nothing})")
    check(len(full.get("matrix") or []) == 17 and not offered, f"16 beside the sources' own, then no more is offered ({len(full.get('matrix') or [])}, {offered})")
    check(len(trem) == 2 and 0.28 < trem[0][1] / trem[0][0] < 0.39 and 0.4 < trem[1][0] / trem[0][0] < 0.6 and 0.28 < trem[1][1] / trem[1][0] < 0.39,
          f"an LFO and a CV on Volume: the CV turns the tremolo down ({trem})")
    # (the user, 2026-12-25: a unipolar LFO on Volume at 100 % did nothing. trem's top is 150 %)
    check(louder and trem and 1.25 < max(louder) / trem[0][0] < 1.42 and 0.45 < min(louder) / max(louder) < 0.55,
          f"a unipolar LFO at 100 % on Volume at 100 %: up to 200 % ({louder and (min(louder), max(louder))}, 150 % is {trem and trem[0][0]})")
    check(strikes in (7, 8, 9), f"two LFOs on V1 Trigger, the second while the first holds it: both strike ({strikes} in 4 s)")


@phase("55")
def envelope_off_phase(sim):
    """a voice without an envelope (an old preset's, off) sounds on; the envelopes and Settings > Voice Start (its own card)"""
    print("== 55: a voice without an envelope: sounds by itself or from a trigger, what stops it, an LFO shapes it; presets")
    env = {"volume": "100", "adsr_attack": "3000", "adsr_decay": "100", "adsr_sustain": "20", "adsr_release": "5"}
    loop = dict(env, play_state_mode="1", play_state_loop_end="800")
    off, other = dict(loop, adsr_active="0"), {"volume": "100"}
    bank = [("OLD", lfo_rows(), None), ("OFF", lfo_rows(), None), ("ONESHOT", lfo_rows(), None),
            ("SHAPED", lfo_rows((-100, 1)), [{"shape": "4", "hz100": "200", "unipolar": "1"}])]
    img = lfo_card(sim, 55, bank, [(dict(loop, adsr_attack="1", adsr_sustain="100"), other), (off, other),
                                   (dict(env, adsr_active="0", play_state_mode="0"), other), (off, other)])
    r = Run(sim, img, "55-envelope", no_wifi=True)
    state = lambda cmd="": ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    load = lambda n: load_now(r, f"tab:preset idle press idle press idle fwd:{n} idle press wait:600", "wait:300")
    PAGE, BACK = "tab:play idle press idle {}", "long wait:200 long wait:200 long wait:200 tab:main wait:200"
    START = "tab:more idle press idle bwd:1 press fwd:1 press wait:300 long wait:500 long wait:300 tab:main wait:200"     # Settings > Voice Start, its last row

    def levels(cmd, ms):
        """after cmd: voice 1's level in each 50 ms, 8000 at full volume"""
        res = r.do(f"{cmd} rec:{ms} audio")
        return [x[1] for x in (res.audio[-1][2] if res and res.audio else [])]
    full = lambda w: bool(w) and min(w) > 7800
    silent = lambda w: bool(w) and max(w) < 80
    r.do("wait:1500 idle")
    was = state()
    hold = levels("gate:1=60 wait:200", 300)                    # with its envelope: a short trigger's sound ends with it
    load(1)
    by_itself = levels("wait:200", 200)
    now = state()
    r.do(START)                                                 # On trigger
    r.do(f"{PAGE.format('fwd:8')} press fwd:1 press idle {BACK}")       # Trigger: On/off: the next one stops it
    latch = [levels("gate:1=60 wait:200", 300) for _ in range(3)]
    r.do(f"{PAGE.format('fwd:8')} press bwd:1 press idle {BACK}")
    load(0)
    load(1)                                                     # (the voice goes on through a preset: stopped by the envelope's)
    silent_first = levels("wait:400", 200)
    begins = levels("gate:1=60 wait:20", 200)                   # at full level at once, not in 3 s
    on = levels("wait:1500", 500)
    again = levels("gate:1=60 wait:100", 500)
    page = state(f"{PAGE.format('fwd:11')} press wait:300 shot:{OUT}/55-none.png")      # no envelope on it: the list
    r.do(BACK)
    given = matrix_set(r, 17, "Voice 1", "V1 Volume", 100)      # Envelope 1 on Volume with no trigger there: ends
    ended = levels("wait:200", 300)
    mine_page = state(f"{PAGE.format('fwd:11')} shot:{OUT}/55-voice.png press wait:300 shot:{OUT}/55-envelope.png")
    r.do(BACK)
    matrix_set(r, 17, "None")
    after = levels("wait:400", 300)                             # taken away: silent until a trigger
    r.do(START)                                                 # By itself again
    alone = levels("wait:400", 300)
    r.do("tab:preset idle press idle fwd:2 press idle type:mine key:save wait:900 long wait:300 long wait:300")
    load(2)
    unplayed = levels("wait:300", 300)                          # without a loop it waits for its trigger all the same
    shot = levels("gate:1=20", 3000)                            # 2 s of sound
    load(3)
    shaped = levels("gate:1=60 wait:100", 2000)
    load(0)
    back = levels("wait:300", 300)                              # a preset with the envelope: silent again
    load(4)
    mine = state()
    r.finish()
    of = lambda st: (st.get("voice_settings") or [{}])[0].get("envelope")
    own = saved_adsr(sim, img, "card-55", "mine")
    check(own and own[0][0] == "0" and own[1][0] == "1", f"a voice without an envelope is saved as one that has it off, for firmware 0.2 ({own})")
    check(of(was) is True and of(now) is False and of(mine) is False, f"an older preset has Envelope 1 on Volume, the others as saved ({of(was)}, {of(now)}, {of(mine)})")
    e1 = (was.get("envelopes") or [{}])[0]
    check([1, 1, 100] in [[m[0] - 16, m[1], m[2]] for m in was.get("matrix") or []] and e1.get("release") == 5 and e1.get("trigger") == "Voice 1",
          f"its voice's envelope is Envelope 1 ({e1}, {was.get('matrix')})")
    check(silent(hold), f"with it a short trigger's sound ends ({hold})")
    check(full(by_itself), f"without one a loop sounds by itself ({by_itself})")
    check(silent(silent_first) and full(begins) and full(on) and full(again), f"Voice Start: On trigger: silent until one, then at full level at once and on ({silent_first}, {begins}, {on[-3:]}, {again[-3:]})")
    check([silent(w) for w in latch] == [False, True, False] and full(latch[0]), f"Trigger On/off: the next trigger stops it, one more starts it ({[w[:2] for w in latch]})")
    check(page.get("menu_name") == "envelopes" and mine_page.get("menu_name") == "adsr", f"Voice > Envelope: the list without one, else its page ({page.get('menu_name')}, {mine_page.get('menu_name')})")
    check(given and silent(ended) and silent(after) and full(alone), f"given one it ends, without it again it stays silent, By itself it sounds ({ended[:3]}, {after[:3]}, {alone[:3]})")
    n = sum(x > 7000 for x in shot)
    check(silent(unplayed) and 36 <= n <= 41, f"a sample without a loop waits for a trigger and plays to its end after one of 20 ms ({n} x 50 ms of 2 s)")
    ups = sum(a < 4000 <= b for a, b in zip(shaped, shaped[1:]))
    check(ups in (3, 4, 5) and min(shaped or [1]) < 80 and max(shaped or [0]) > 7800, f"an LFO on Volume shapes it on and on (up {ups} times in 2 s)")
    check(silent(back), f"a preset with the envelope ends it ({back})")


def saved_adsr(sim, img, name, preset):
    """each voice's own envelope in a saved preset, as firmware 0.2 and older reads it: active, attack, sustain, release"""
    path = find(export(sim, img, name), "BANKS/DEFAULT.JSN")
    for p in json.load(open(path))["bank"] if path else []:
        if p.get("presetName", "").lower() == preset:
            return [[v.get(f"adsr_{k}") for k in ("active", "attack", "sustain", "release")] for v in p["paramData"]["voiceParameters"]]


@phase("60")
def envelopes_phase(sim):
    """Play > Envelopes: on a volume, at less than 100 %, turned round, by another trigger, on other destinations (its own card)"""
    print("== 60: Play > Envelopes: the pages, levels, amounts, triggers, their settings moved; presets")
    voice = {"volume": "100", "play_state_mode": "1", "play_state_loop_end": "800"}
    mute = {"volume": "0", "macro_osc": {"source": "1", "model": "0"}}
    env = lambda **kw: dict({"attack": "1", "decay": "1", "sustain": "100", "release": "100", "trigger": "0"}, **{k: str(v) for k, v in kw.items()})
    def data(envs, more, **kw):
        return dict({"envelopes": envs, "modMatrixMore": [{"source": str(a), "amount": str(b), "destination": str(c)} for a, b, c in more]}, **kw)
    E1, E2 = 16, 17                         # the sources' numbers
    V1_VOL, V1_PAN, E1_RELEASE, E1_TRIG, L1_LEVEL, L1_SPEED = 1, 2, 13, 66, 78, 79
    lfo = [{"shape": "4", "hz100": "200", "unipolar": "1"}]
    bank = [("OLD", lfo_rows(), None),
            ("HALF", [], data([env()], [(E1, 50, V1_VOL)])),
            ("DUCK", [], data([env(trigger=1)], [(E1, -100, V1_VOL)])),
            ("OTHER", [], data([env(trigger=1, sustain=50)], [(E1, 100, V1_VOL)])),
            ("PULSE", lfo_rows((100, E1_TRIG)), data([env(trigger=3, release=20)], [(E1, 100, V1_VOL)], lfos=lfo)),
            ("PANNED", [], data([env(trigger=1, attack=100)], [(E1, 100, V1_PAN)])),
            ("LONGER", [], data([env(release=20), env(release=3000)], [(E1, 100, V1_VOL), (E2, 5, E1_RELEASE)])),
            ("SHALLOW", lfo_rows((100, V1_VOL)), data([env(trigger=1)], [(E1, 100, L1_LEVEL)], lfos=[dict(lfo[0], unipolar="0")])),
            ("FASTER", lfo_rows((-100, V1_VOL)), data([env(trigger=1)], [(E1, 50, L1_SPEED)], lfos=[dict(lfo[0], hz100="100")])),
            ("TWO", [], data([env(), env(trigger=1)], [(E1, 100, V1_VOL), (E2, 100, V1_VOL)]))]
    img = lfo_card(sim, 60, bank, [None] + [(voice, mute)] * 9)
    r = Run(sim, img, "60-envelopes", no_wifi=True)
    state = lambda cmd="": ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    load = lambda n: load_now(r, f"tab:preset idle press idle press idle fwd:{n} idle press wait:600", "wait:500")
    ENVS, BACK = "tab:play idle fwd:5 press idle", "long wait:200 long wait:200 long wait:200 tab:main wait:200"

    def both(cmd, ms):
        res = r.do(f"{cmd} rec:{ms} audio")
        return [(x[1], x[2]) for x in (res.audio[-1][2] if res and res.audio else [])]
    levels = lambda cmd, ms: [x[0] for x in both(cmd, ms)]
    about = lambda w, v, by=120: bool(w) and all(abs(x - v) <= by for x in w)
    r.do("wait:1500 idle")
    # the pages: Envelope 3's Attack, Sustain and Trigger turned
    listed = state(f"{ENVS} shot:{OUT}/60-envelopes.png")
    st = state(f"fwd:2 press idle press lfwd:9 press fwd:2 press lbwd:40 press fwd:2 press fwd:2 press idle shot:{OUT}/60-envelope.png")
    r.do(BACK)
    matrix_set(r, 19, "Voice 1", "V1 Cutoff", 60)
    r.do(f"tab:play idle bwd:1 press wait:300 bwd:3 wait:300 shot:{OUT}/60-matrix.png {BACK}")
    load(1)
    half = levels("wait:300", 200), levels("gate:1=on wait:300", 200), levels("gate:1=off wait:600", 200)
    load(2)
    duck = levels("wait:300", 200), levels("gate:2=on wait:300", 200), levels("gate:2=off wait:600", 200)
    load(3)
    other = levels("wait:300", 200), levels("gate:2=on wait:300", 200), levels("gate:2=off wait:600", 200), levels("gate:1=on wait:100", 150)
    r.do("gate:1=off")
    load(4)
    pulses = levels("wait:100", 2000)
    load(5)
    pan = both("wait:300", 200), both("gate:2=on wait:500", 200), both("gate:2=off wait:600", 200)
    load(6)
    longer = levels("gate:1=200", 1200)
    load(7)
    shallow = levels("wait:300", 1000), levels("gate:2=on wait:100", 1000)
    r.do("gate:2=off")
    load(8)
    faster = levels("wait:300", 2000), levels("gate:2=on wait:100", 1000)
    r.do("gate:2=off")
    load(9)
    two = levels("gate:1=on wait:200", 150), levels("gate:2=on wait:200", 150), levels("gate:2=off wait:400", 150)
    r.do("gate:1=off")
    r.finish()
    check(listed.get("menu_name") == "envelopes" and st.get("menu_name") == "adsr", f"Play > Envelopes: the list and a page ({listed.get('menu_name')}, {st.get('menu_name')})")
    e3 = lambda s: {k: v for k, v in ((s.get("envelopes") or [{}] * 3)[2]).items() if k != "level"}
    check(e3(st).get("attack") == 11 and e3(st).get("sustain") == 60 and e3(st).get("trigger") == "Either voice", f"its settings by the encoder ({e3(st)})")
    check(about(half[0], 4000) and about(half[1], 8000) and about(half[2], 4000), f"at 50 % on Volume: from half up to the setting, and the voice sounds on ({half})")
    check(about(duck[0], 8000) and about(duck[1], 0) and about(duck[2], 8000), f"at -100 % voice 2's trigger turns voice 1 down ({duck})")
    check(about(other[0], 0) and about(other[1], 4000) and about(other[2], 0) and about(other[3], 0),
          f"voice 2's trigger opens voice 1's loop, its own trigger does not ({other})")
    ups = sum(a < 4000 <= b for a, b in zip(pulses, pulses[1:]))
    check(ups in (3, 4, 5) and min(pulses or [1]) < 80 and max(pulses or [0]) > 7800, f"an LFO on Env 1 Trigger strikes it ({ups} times in 2 s)")
    check(all(abs(a - b) < 200 for a, b in pan[0] + pan[2]) and all(a < 200 < 7800 < b for a, b in pan[1]), f"an envelope on Pan: to the right and back ({pan})")
    n = sum(x > 1000 for x in longer)
    check(4 <= n <= 9, f"Envelope 2 on Env 1 Release makes it longer ({n} x 50 ms over an eighth; without it none)")
    check(about(shallow[0], 8000) and max(shallow[1] or [0]) > 15000 and min(shallow[1] or [1]) < 80, f"an envelope on LFO 1 Level lets it in ({shallow})")
    ups = [sum(a < 4000 <= b for a, b in zip(w, w[1:])) for w in faster]
    # (1 Hz and 4 Hz: windows of 50 ms do not always see the pauses of 8 Hz)
    check(1 <= ups[0] <= 3 and 3 <= ups[1] <= 5, f"and on LFO 1 Speed at 50 % makes it 4 times as fast (up {ups[0]} times in 2 s, {ups[1]} in 1 s)")
    check(about(two[0], 0) and about(two[1], 8000) and about(two[2], 0), f"two on a Volume: only with both open ({two})")


@phase("61")
def tape_matrix_phase(sim):
    """the tape by the CV Matrix: Play, Rec, the parts, a track's level (its own card); a tape copied"""
    print("== 61: the tape by the CV Matrix: Play, Rec, Next, Previous, a track's level; a tape copied")
    img = lfo_card(sim, 61, [("OLD", lfo_rows(), None)])
    r = Run(sim, img, "61-tape", no_wifi=True)
    state = lambda cmd="": ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    tape = lambda cmd="": state(cmd).get("tape") or {}

    def heard(cmd, ms):
        res = r.do(f"{cmd} rec:{ms} audio")
        return max([x[1] for x in (res.audio[-1][2] if res and res.audio else [])] or [0])
    near = lambda t, a, b: abs(t.get("loop_in_ms", 0) - a) < 3 and abs(t.get("loop_out_ms", 0) - b) < 3
    r.do("wait:1500 idle " + " ".join(f"cv:{k}=2048" for k in range(3, 9)))
    tape("tape:new=SONG tape:to=1/voice1 tape:rec tape:play gate:1=2000 tape:stop tape:recoff wait:300")
    sets = [matrix_set(r, 3, "Tape", "Tape Play", 100), matrix_set(r, 4, "Tape", "Tape Rec", 100), matrix_set(r, 5, "Tape", "Tape Next", 100),
            matrix_set(r, 6, "Tape", "Tape Previous", 100), matrix_set(r, 7, "Tape", "Track 1 Level", -100)]
    r.do(f"tab:play idle bwd:1 press idle fwd:3 idle shot:{OUT}/61-matrix.png long idle long idle tab:main idle tape:seek=0")
    high = lambda k, ms=200: f"cv:{k}=4095 wait:{ms} cv:{k}=2048 wait:200 "
    on, still = tape("cv:3=4095 wait:300"), tape("cv:3=2048 wait:300")
    # (CV 7 at its lowest: as set; high: silent, by its -100 %)
    loud = heard("cv:7=1 tape:seek=0 wait:100", 500)
    quiet = heard("cv:7=4095 tape:seek=200 wait:100", 300)
    r.do("cv:7=2048")
    off = tape(high(3))
    r.do("tape:loop=1000/2000 tape:seek=1000")
    parts = [tape(high(5)), tape(high(5)), tape(high(6))]
    # the game: Rec, held as it begins, is let go of; triggers in it do nothing, and one held on to its end neither
    armed = tape("cv:4=4095 wait:300")
    playing = state(f"tab:more idle fwd:2 idle press idle {GAME_ENTER} wait:300")
    played = tape(f"cv:4=2048 wait:200 {high(3)}{high(5)}cv:4=4095 wait:300")
    left = state("press:1700 wait:500")
    r.do("cv:4=2048 wait:200 tape:loop=off tape:seek=4000 tape:to=2/mix")
    r.do(high(3))
    recs, done = tape("cv:4=4095 wait:300"), tape("cv:4=2048 wait:500")
    # taken away while it is held: Rec is let go of
    r.do("cv:4=4095 wait:300")
    matrix_set(r, 4, "None")
    gone = tape("wait:300")
    r.do("tape:stop cv:4=2048")
    # Tapes > Copy
    copied = state(f"tab:tape wait:300 bwd:1 press wait:300 bwd:1 press wait:300 bwd:4 wait:100 shot:{OUT}/61-copy.png press wait:3000 shot:{OUT}/61-copied.png")
    opened = tape("press wait:1500")
    r.finish()
    d = export(sim, img, "card-61")
    check(all(sets), f"the group Tape, five destinations ({sets})")
    check(on.get("playing") is True and still.get("playing") is True and off.get("playing") is False, "Tape Play: one trigger starts, the next one stops")
    check(loud > 7800 and quiet < 100, f"Track 1 Level at -100 %: a high CV silences it ({loud}, {quiet})")
    check(near(parts[0], 2000, 3000) and near(parts[1], 3000, 4000) and near(parts[2], 2000, 3000), f"Next, Next, Previous ({[t.get('loop_in_ms') for t in parts]})")
    t0, t1 = playing.get("tape") or {}, left.get("tape") or {}
    check(armed.get("armed") is True and playing.get("menu_name") == "game" and left.get("menu_name") == "main" and not any(t.get("armed") or t.get("playing") or not near(t, 2000, 3000) for t in (t0, played, t1)),
          f"the game: no trigger reaches the tape, Rec is let go of ({[(t.get('armed'), t.get('playing'), t.get('loop_in_ms')) for t in (armed, t0, played, t1)]})")
    check(recs.get("recording") is True and done.get("recording") is False and done.get("playing") is True and done.get("clips") == 2, f"Tape Rec: records while it is high ({recs.get('recording')}, {done.get('clips')})")
    check(gone.get("armed") is False and gone.get("recording") is False, "taken away while high: Rec is let go of")
    check((copied.get("tape") or {}).get("name") == "SONG" and opened.get("name") == "SONG_2" and opened.get("clips") == 3 and find(d, "TAPE/SONG/POOL.RAW") is not None
          and find(d, "TAPE/SONG_2/POOL.RAW") is not None, f"Tapes > Copy makes SONG_2; a press opens it ({(copied.get('tape') or {}).get('name')}, {opened.get('name')}, {opened.get('clips')})")


@phase("62")
def link_phase(sim):
    """Ableton Link: its tempo and beats are the module's (its own card; the simulator has a session of its own)"""
    print("== 62: Ableton Link: the tempo from its session, an LFO by it; off again")
    # LFO 1 a square of a beat on Volume: the level heard is silent and full in turns
    img = lfo_card(sim, 62, [("OLD", lfo_rows((-100, 1)), [{"shape": "4", "unipolar": "1", "clocked": "1", "div": "3"}])])
    r = Run(sim, img, "62-link")
    state = lambda cmd="": ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    def turns(ms):
        res = r.do(f"rec:{ms} audio")
        w = [x[1] for x in (res.audio[-1][2] if res and res.audio else [])]
        return sum(a < 4000 <= b for a, b in zip(w, w[1:]))
    r.do("wait:1500 idle gate:1=on")
    before = state()
    # Play > Tempo > Link: on and off by the page
    page = state(f"tab:play idle fwd:3 press idle bwd:1 idle press idle shot:{OUT}/62-off.png")
    lit = state("press fwd:1 press wait:1500")
    tempo = state(f"long wait:300 idle fwd:1 idle press fwd:20 press wait:300 shot:{OUT}/62-tempo.png")
    dark = state("bwd:1 idle press idle press bwd:1 press wait:1500")
    r.do("long wait:300 fwd:1 press bwd:20 press idle long wait:300 long wait:300 tab:main wait:300")
    # Voice > Source > Link: Link comes on by itself, the session's channel, Delay 2 beats; both voices; Sample again: all off
    SRC = "tab:play idle {}press idle fwd:9 press idle "
    chosen = state(SRC.format("fwd:1 ") + f"press fwd:9 press wait:1500 shot:{OUT}/62-source.png")
    beats2 = state(f"fwd:2 press fwd:1 press wait:1500 shot:{OUT}/62-beats.png")
    bar = state(f"press fwd:1 press wait:4500 shot:{OUT}/62-bar.png")
    r.do("press bwd:2 press idle long wait:300 long wait:300 tab:main wait:300")
    both = state(SRC.format("") + "press fwd:9 press wait:500 tab:main gate:1=on gate:2=on wait:1500")
    r.do("gate:1=off gate:2=off wait:500 " + SRC.format("") + "press bwd:9 press idle tab:main wait:300")
    ended = state(SRC.format("fwd:1 ") + "press bwd:9 press wait:1500")
    r.do("tab:main wait:300 gate:1=on wait:500")
    on = state("link:on wait:300")
    fast = state("link:180 wait:500")
    n = turns(4000)
    # Link Audio: another device's channel (a sine, a quarter of full scale) as voice 1's source, by its envelope; then its own again
    r.do("gate:1=off wait:500")
    took = state("link:from=0/1/200 wait:600")
    def level(cmd):
        res = r.do(f"{cmd} rec:400 audio")
        w = [x[1] for x in (res.audio[-1][2] if res and res.audio else [])]
        return (min(w), max(w)) if w else (0, 0)
    quiet = level("wait:100")
    r.do("link:120 gate:1=on")
    heard = level("wait:300")
    later = state("wait:2000")
    # by the beats: 1 late (500 ms at 120), also after a silence and with another tempo
    r.do("gate:1=off wait:200")
    state("link:from=0/1/-1 wait:1500 gate:1=on wait:1200")
    by = [state("wait:100"), state("gate:1=off wait:2500 gate:1=on wait:900"), state("link:90 wait:4000"), state("link:120 wait:4000")]
    r.do("gate:1=off wait:100 link:from=0/1/200 wait:600 gate:1=on")
    back = state("link:from=off wait:300")
    r.do("gate:1=on")
    off = state("link:off wait:300")
    slow = turns(4000)
    r.finish()
    of = lambda s: ((s.get("link") or {}).get("on"), (s.get("tempo") or {}).get("bpm"))
    au = lambda s: [((s.get("link") or {}).get("audio") or {}).get(k) for k in ("from", "voice", "gaps")]
    eng2 = lambda s: [v.get("engine") for v in s.get("voices") or []]
    check(page.get("menu_name") == "link" and of(page)[0] is False and of(lit)[0] is True and of(dark)[0] is False, f"Play > Tempo > Link: a page, on and off ({page.get('menu_name')}, {of(page)}, {of(lit)}, {of(dark)})")
    ca, cb = chosen["link"]["audio"], beats2["link"]["audio"]
    check(of(chosen)[0] is True and ca["from"] == "Tone / Sine" and ca["beats"] == 1 and cb["beats"] == 2 and cb["packets"] > 100, f"Voice > Source > Link: on by itself, with its Delay ({of(chosen)}, {ca}, {cb})")
    cc = bar["link"]["audio"]
    check(cc["beats"] == 4 and cc["gaps"] == 0 and cc["packets"] > 300, f"and a bar late ({cc})")
    check(eng2(both) == ["Link", "Link"] and both["link"]["audio"]["gaps"] == 0 and abs(both["link"]["audio"]["off_ms"]) < 8, f"both voices play it ({eng2(both)}, {both['link']['audio']})")
    check(of(ended)[0] is False and ended["link"]["audio"]["from"] == "" and "Link" not in eng2(ended), f"Sample again: Link goes off ({of(ended)}, {eng2(ended)})")
    by = [[round(b["link"]["audio"].get(k), 1) for k in ("beats", "off_ms", "ms", "gaps")] for b in by]
    check(all(b[0] == 1 and abs(b[1]) < 8 and abs(b[2] - ms) < 130 for b, ms in zip(by, (500, 500, 667, 500))), f"Link Audio by the beats: 1 late, after a silence and another tempo too ({by})")
    check(of(tempo) == (True, 140), f"BPM turned is the session's ({of(tempo)})")
    check(of(before) == (False, 120) and of(on) == (True, 120), f"off at first; on it begins with the menu's tempo ({of(before)}, {of(on)})")
    check(of(fast) == (True, 180) and of(off) == (False, 120), f"the session's tempo is the module's; off, the menu's again ({of(fast)}, {of(off)})")
    a0, a1 = [(x.get("link") or {}).get("audio") or {} for x in (took, later)]
    eng = [((x.get("voices") or [{}])[0]).get("engine") for x in (on, took, back)]
    check(a0.get("from") == "Tone / Sine" and a0.get("voice") == 1 and eng[1] == "Link" and eng[0] == eng[2] != "Link", f"Link Audio: a channel as voice 1's source, and its own again ({a0.get('from')}, {eng})")
    check(quiet[1] < 80 and heard[1] > 4000, f"it is heard by the voice's envelope ({quiet}, {heard})")
    check(a1.get("gaps") == 0 and a1.get("lost") == 0 and a1.get("packets", 0) > 200 and 120 < a1.get("ms", 0) < 280, f"without a gap, about 200 ms in hand ({a1})")
    check(n > slow >= 1 and abs(n / slow - 1.5) < 0.35, f"an LFO by the clock goes by it ({n} times in 4 s at 180, {slow} at 120)")


@phase("64")
def compressor_phase(sim):
    """Effects > Compressor: its page, a preset's, what it does to a constant sound, the duck by the beat and by voice 1 (its own card)"""
    print("== 64: Effects > Compressor: off at first; loud and quiet closer; Duck by the beat, by voice 1's trigger; the page")
    comp = lambda **kw: {"effectsParameters": dict({"tempo_bpm": "120", "comp_is_active": "1", "comp_mix": "100"}, **{f"comp_{k}": str(v) for k, v in kw.items()})}
    img = lfo_card(sim, 64, [("OLD", lfo_rows(), None), ("COMP", lfo_rows(), comp(amount=100, duck=0)), ("BEAT", lfo_rows(), comp(amount=0, duck=100, duck_by=1)),
                             ("KICK", lfo_rows(), comp(amount=0, duck=100, duck_by=0)),
                             ("VOICES", lfo_rows(), comp(is_active=0, v1_amount=100, v1_mix=100, v2_amount=30, v2_mix=60)),
                             ("KICK2", lfo_rows(), comp(amount=0, duck=100, duck_by=2))])
    r = Run(sim, img, "64-compressor")
    state = lambda cmd="": ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    BACK = "long wait:300 long wait:300 long wait:300 tab:main wait:200"        # (a note's waveform there is never still)
    load = lambda n: (load_now(r, f"gate:1=off tab:preset idle press idle press idle fwd:{n} idle press wait:1200"), r.do("tab:main wait:300"))

    def heard(cmd, ms):
        res = r.do(f"{cmd} rec:{ms} audio")
        return [x[1] for x in (res.audio[-1][2] if res and res.audio else [])]     # the level in each 50 ms, 8000 at Volume 100
    mid = lambda w: sorted(w)[len(w) // 2] if w else -1
    r.do("wait:1500 idle")
    old = state().get("compressor") or {}
    plain = mid(heard("gate:1=on wait:700", 500))
    page = state(f"tab:play idle fwd:2 press idle fwd:3 press idle press fwd:1 press idle fwd:1 press fwd:100 press idle wait:600 shot:{OUT}/64-page.png")
    by_page = mid(heard("wait:300", 500))
    off = state(f"bwd:1 press bwd:1 press idle {BACK}").get("compressor") or {}
    again = mid(heard("wait:300", 500))
    load(1)
    st = state().get("compressor") or {}
    loud = mid(heard("gate:1=on wait:1000", 500))
    quiet = mid(heard(f"tab:play idle press idle press bwd:90 press idle {BACK} wait:1200", 500))
    load(2)
    beat = heard("gate:1=on wait:700", 3000)
    load(3)
    kick = heard("gate:1=on wait:100 gate:1=off wait:300 gate:1=on wait:60", 400)
    load(4)
    vst = state().get("compressor") or {}
    v_loud = mid(heard("gate:1=on wait:1000", 500))
    v_low = mid(heard(f"tab:play idle press idle press bwd:90 press idle {BACK} wait:1200", 500))
    v_page = state(f"gate:1=off tab:play idle fwd:2 press idle fwd:3 press idle fwd:5 press bwd:100 press fwd:3 press bwd:20 press idle shot:{OUT}/64-voices.png").get("compressor") or {}
    load(5)
    kick2 = heard("gate:1=on wait:1000 gate:2=on wait:20", 700)     # (voice 2 plays its own over the ducked constant)
    kick2_v1 = heard("gate:2=off wait:1500 gate:1=off wait:300 gate:1=on wait:60", 400)
    turned = [(state(f"tab:play idle fwd:2 press idle fwd:3 press idle fwd:4 press fwd:1 press idle" if k == 0 else "press fwd:1 press idle").get("compressor") or {}).get("duck_by") for k in range(3)]
    r.finish()
    c = page.get("compressor") or {}
    check([old.get(k) for k in ("active", "amount", "mix", "duck", "duck_by")] == [False, 40, 100, 0, 0] and abs(plain - 8000) < 100, f"an older preset: off, the sound as it was ({old}, {plain})")
    check(page.get("menu_name") == "compressor" and c.get("active") is True and c.get("amount") == 100 and 13 < c.get("reduction", 0) < 17 and abs(by_page - 9450) < 500,
          f"Play > Effects > Compressor: on, Amount 100 %; it shows its reduction ({page.get('menu_name')}, {c}, {by_page})")
    check(off.get("active") is False and abs(again - 8000) < 100, f"off again: the sound as it was ({off}, {again})")
    check(st.get("active") is True and st.get("amount") == 100 and abs(loud - 9450) < 500 and abs(quiet - 5170) < 500, f"from a preset; a sound 20 dB quieter is 5 dB quieter ({st}, {loud}, {quiet})")
    check([vst.get(k) for k in ("active", "v1_amount", "v1_mix", "v2_amount", "v2_mix")] == [False, 100, 100, 30, 60] and [old.get(k) for k in ("v1_amount", "v1_mix", "v2_amount", "v2_mix")] == [0, 100, 0, 100],
          f"the voices' own: from a preset, off in an older one ({vst})")
    check(abs(v_loud - 9450) < 500 and abs(v_low - v_loud / 10) < 60, f"voice 1's: as the main one's; Volume comes after it ({v_loud}, at 10 %: {v_low})")
    check([v_page.get(k) for k in ("active", "v1_amount", "v1_mix", "v2_amount", "v2_mix")] == [False, 0, 100, 30, 40], f"their rows on the page ({v_page})")
    dips = sum(a >= 4000 > b for a, b in zip(beat, beat[1:]))
    check(dips in (5, 6, 7) and min(beat or [9999]) < 1500 and max(beat or [0]) > 7800, f"Duck by the beat: down and up twice a second at 120 BPM ({dips} in 3 s, {min(beat or [-1])} to {max(beat or [-1])})")
    check(len(kick) > 5 and min(kick) > 7500, f"Duck by voice 1: its own sound stays ({kick})")
    check(len(kick2) > 5 and min(kick2) < 6500 and len(kick2_v1) > 5 and min(kick2_v1) > 7500, f"Duck by voice 2: voice 1 goes down at voice 2's trigger, not at its own ({kick2}, {kick2_v1})")
    check(turned == [1, 0, 2], f"Duck by on the page: V2's trigger, the beat, V1's trigger, round again ({turned})")


@phase("65")
def chorus_phase(sim):
    """Effects > Chorus: its page, a preset's, the sends of voice, tape and page (its own card)"""
    print("== 65: Effects > Chorus: nothing at first; the voice's send, the tape's; its page and the Mixer's row")
    cho = lambda **kw: {"effectsParameters": dict({"chorus_is_active": "1"}, **{f"chorus_{k}": str(v) for k, v in kw.items()})}
    img = lfo_card(sim, 65, [("OLD", lfo_rows(), None), ("SENT", lfo_rows(), cho(rate=35, depth=0, width=0, send_v1=100, send_v2=20, send_in=30)),
                             ("SWING", lfo_rows(), cho(rate=60, depth=100, width=100, send_v1=100)), ("TAPE", lfo_rows(), cho(rate=35, depth=0, width=0))], tone=405)     # (3 1/4 turns in the middle delay: left and right differ)
    r = Run(sim, img, "65-chorus")
    state = lambda cmd="": ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    load = lambda n: (load_now(r, f"gate:1=off tab:preset idle press idle press idle fwd:{n} idle press wait:1200"), r.do("tab:main wait:300"))

    def heard(cmd, ms):
        res = r.do(f"{cmd} rec:{ms} audio")
        return [x[1:3] for x in (res.audio[-1][2] if res and res.audio else [])]     # left and right in each 50 ms
    mid = lambda w: sorted(x[0] for x in w)[len(w) // 2] if w else -1
    r.do("wait:1500 idle")
    old = state().get("chorus") or {}
    plain = mid(heard("gate:1=on wait:700", 500))
    page = state(f"gate:1=off tab:play idle fwd:2 press idle fwd:4 press idle press fwd:1 press fwd:4 press fwd:100 press idle wait:600 shot:{OUT}/65-page.png")
    load(1)
    st = state().get("chorus") or {}
    still = heard("gate:1=on wait:1000", 1000)
    # the same sends on the Voice pages and External In's: 100 less 10, 20 and 5 more, 30 less 10
    BACK = "press idle long idle long idle long idle"
    r.do(f"gate:1=off wait:600 tab:play idle press idle fwd:7 press bwd:10 idle shot:{OUT}/65-voice.png {BACK}")
    r.do(f"tab:play idle fwd:1 press idle fwd:7 press fwd:5 {BACK}")
    there = state(f"tab:play idle fwd:2 press idle fwd:1 press idle fwd:5 press bwd:10 idle shot:{OUT}/65-in.png press idle").get("chorus") or {}
    r.do("long idle long idle long idle")
    others = [(state().get("reverb") or {}).get(k) for k in ("send_v1", "send_v2", "send_in")]
    load(2)
    swing = heard("gate:1=on wait:1000", 2000)
    load(3)
    # a take of voice 1, played back with its Chorus Send at 100
    state("tape:new=SONG tape:mix=1/100/0/0 tape:to=1/voice1 tape:rec tape:play wait:300 gate:1=1500 wait:300 tape:stop")
    dry = mid(heard("tape:seek=0 tape:play wait:800", 400))
    sent = state("tape:stop tape:sends=1/0/0/100").get("tape") or {}
    wet = mid(heard("tape:seek=0 tape:play wait:800", 400))
    kept = state("tape:stop tape:close tape:open=SONG").get("tape") or {}
    r.finish()
    c = page.get("chorus") or {}
    check([old.get(k) for k in ("active", "rate", "depth", "width", "send_v1", "send_v2", "send_in")] == [False, 35, 40, 100, 0, 0, 0] and abs(plain - 8000) < 100,
          f"an older preset: off, nothing sent, the sound as it was ({old}, {plain})")
    check(page.get("menu_name") == "chorus" and c.get("active") is True and c.get("send_v1") == 100, f"Play > Effects > Chorus: on, V1 Send 100 % ({page.get('menu_name')}, {c})")
    check([st.get(k) for k in ("active", "depth", "width", "send_v1", "send_v2", "send_in")] == [True, 0, 0, 100, 20, 30], f"from a preset ({st})")
    turned = [there.get(k) for k in ("send_v1", "send_v2", "send_in")]
    check(turned[0] in range(70, 100) and turned[1] in range(21, 60) and turned[2] in range(0, 30) and not any(others),
          f"Chorus Send on Voice 1, Voice 2 and External In: the same as on the Chorus page, the reverb's left alone ({turned}, {others})")
    print("   levels, for the record:", mid(still), swing[:8], dry, wet)
    spread = max(x[0] for x in still) - min(x[0] for x in still) if still else 9999        # (50 ms are not whole turns of the tone: 1 %)
    check(spread < 0.02 * mid(still) and abs(mid(still) - plain) > 300, f"Depth 0: heard, and still ({mid(still)}, within {spread})")
    check(swing and max(x[0] for x in swing) - min(x[0] for x in swing) > 1000 and max(abs(x[0] - x[1]) for x in swing) > 500, f"Depth 100: it swings, left and right apart ({swing[:6]})")
    of = lambda t: [m.get("chorus_send") for m in (t.get("mix") or [])]
    check(of(sent) == [100, 0, 0, 0] and of(kept) == of(sent), f"the tape's Chorus Send, kept with the tape ({of(sent)}, {of(kept)})")
    check(dry > 1000 and abs(wet - dry) > 300, f"and heard ({dry}, {wet})")


def mixed_places(d):
    """card-57's mix of tracks 1 and 2 onto 3: where in it (ms) each sound recorded before it is, to the sample; -1: it is not"""
    clips = json.load(open(find(d, "TAPE/SONG/TAPE.JSN")))["tracks"][2]["clips"]
    if len(clips) != 1:
        return []
    _, at, n = clips[0]
    with open(find(d, "TAPE/SONG/POOL.RAW"), "rb") as f:
        raw = f.read(2 * (at + n))
    pcm = array.array("h", raw[:2 * at])
    loud = [i for i, v in enumerate(pcm) if abs(v) > 20]
    cut = [0] + [i for i in range(1, len(loud)) if loud[i] - loud[i - 1] > 2000] + [len(loud)]
    found = [raw[2 * at:].find(raw[2 * loud[x]:2 * loud[y - 1] + 2]) for x, y in zip(cut, cut[1:]) if y > x]
    return [round(b / 2 / 44.1) if b >= 0 else -1 for b in found]


@phase("57")
def tape_phase(sim):
    """the tape in the whole firmware, by the harness (it has no page yet); its own card"""
    print("== 57: the tape: a voice recorded and played back in its place, a second track, undo, kept on the card")
    img = lfo_card(sim, 57, [("OLD", lfo_rows(), None)])
    r = Run(sim, img, "57-tape")
    state = lambda cmd="": ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    tape = lambda cmd: state(" ".join(f"tape:{c}" if ":" not in c else c for c in cmd.split())).get("tape") or {}

    def heard(cmd, ms):
        res = r.do(f"{cmd} rec:{ms} audio")
        return [(x[0], x[1]) for x in (res.audio[-1][2] if res and res.audio else [])]     # ms, level in each 50 ms
    r.do("wait:1500 idle")
    none = tape("play")
    new = tape("new=SONG mix=1/100/0/0 mix=2/100/0/0 to=1/voice1")
    twice = tape("new=SONG")
    # 1 s of nothing, 1 s of voice 1, 0.5 s of nothing
    first = tape("open=SONG rec play wait:1000 gate:1=1000 wait:500 stop")
    silent = heard("tape:seek=0", 300)
    back = heard("tape:play", 2600)
    r.do("tape:stop")
    idle_web = web_json("GET", "/api/info")[1]
    tape("seek=0 play")
    busy = web_json("GET", "/api/info")[1]
    no_wav = web("GET", "/api/sounds/wav?name=LEVEL")[0]
    # voice 2 beside it, 0.5 s from 0.3 s on, punched in while the tape plays
    tape("stop seek=0 to=2/voice2 play wait:300 rec gate:2=500 recoff stop wait:3000")
    both = heard("tape:seek=0 tape:play", 2600)
    undone = tape("stop undo")
    without = heard("tape:seek=0 tape:play", 1000)
    closed = tape("stop redo close")
    r.finish()
    r = Run(sim, img, "57-tape-2", no_wifi=True)
    r.do("wait:1500 idle")
    kept = tape("open=SONG")
    again = heard("tape:play", 2600)
    # edits: track 1's second moved to 4 s, dropped once more; both tracks mixed onto track 3
    r.do("tape:stop")
    lifted = tape("loop=500/2500 lift=1/loop loop=off")
    gone = heard("tape:seek=1000 tape:play", 700)
    dropped = tape("stop seek=4000 drop=1 drop=1")
    moved = heard("tape:seek=4000 tape:play", 4200)
    back2 = tape("stop undo undo undo")
    whole = heard("tape:seek=0 tape:play", 2600)
    onto = tape("stop mixdown=3")
    onto_heard = heard("tape:seek=0 tape:play", 2600)
    r.do("tape:stop")
    r.finish()
    d = export(sim, img, "card-57")
    on = lambda w: [x[0] for x in w if x[1] > 1000]
    span = lambda w: (min(on(w)), max(on(w))) if on(w) else (-1, -1)
    check(not none.get("open") and new.get("open") and new.get("error") == "ok" and new.get("left_s", 0) > 200 and twice.get("open")
          and twice.get("error") == "there is one of that name", f"a tape is made; not a second one of its name ({new}, {twice})")
    check(first.get("clips") == 1 and first.get("undo") == 1 and first.get("dry") == 0 and max(x[1] for x in silent or [(0, 0)]) < 80,
          f"voice 1 recorded ({first})")
    a, b = span(back)
    check(900 <= a <= 1100 and 850 <= b - a <= 1050, f"it comes back where it was: from {a} to {b} ms")
    check(idle_web.get("playing") is False and busy.get("playing") is True and no_wav == 409,
          f"the web server waits while the tape plays ({no_wav})")
    c = span(both)[0]
    check(250 <= c <= 400 and abs(span(both)[1] - b) <= 100, f"a second track beside it, from {c} ms")
    check(undone.get("undo") == 0 or undone.get("redo") == 1, f"undo ({undone})")
    check(max([x[1] for x in without if x[0] < 800] or [0]) < 80, "the second track is gone")
    top = lambda w: max([x[1] for x in w] or [0])
    check(abs(lifted.get("held_ms", 0) - 2000) < 3 and lifted.get("undo") == 1 and top(gone) < 80, f"a part lifted: silent there ({lifted.get('held_ms')}, {top(gone)})")
    m0, m1 = span(moved)
    check(abs(dropped.get("pos_ms", 0) - 8000) < 5 and dropped.get("undo") == 3 and abs(m0 - (a - 500)) <= 100 and abs(m1 - (b - 500 + 2000)) <= 100,
          f"dropped twice, one after the other ({dropped.get('pos_ms')} ms, sound from {m0} to {m1})")
    level = lambda w, ms: max([x[1] for x in w if abs(x[0] - ms) <= 100] or [0])
    check(back2.get("undo") == 0 and back2.get("clips") == 2 and all(abs(x - y) <= 100 for x, y in zip(span(whole), span(again))), f"undone ({back2.get('undo')}, {span(whole)})")
    # heard: a point counts where the sound neither begins nor ends (the two recordings begin up to 100 ms after the tape, on
    # a busy computer, and a step of 50 ms with the edge in it is as loud as chance has it); on the card: to the sample, below
    steady = [t for t in range(200, 2400, 100) if max(lv := [level(whole, t + e) for e in (-150, -100, 0, 100, 150)]) - min(lv) < 100]
    check(onto.get("mixed_track") == 3 and onto.get("clips") == 1 and onto.get("undo") == 1 and onto.get("mixed") == ""
          and any(level(whole, t) > 1000 for t in steady) and all(abs(level(onto_heard, t) - level(whole, t)) < 300 for t in steady)
          and all(abs(x - y) <= 100 for x, y in zip(span(onto_heard), span(whole))),
          f"mixed onto track 3: it sounds the same ({onto.get('mixed_track')}, {onto.get('clips')}, {span(onto_heard)} {span(whole)}, {[(t, level(onto_heard, t), level(whole, t)) for t in steady]})")
    placed = mixed_places(d)
    check(len(placed) == 2 and abs(placed[0] - a) <= 100 and abs(placed[1] - c) <= 100, f"and its file has both sounds, to the sample, each in its place ({placed} ms)")
    check(not closed.get("open") and kept.get("open") and kept.get("clips") == 2 and abs(span(again)[0] - c) <= 100 and find(d, "TAPE/SONG/TAPE.JSN") is not None,
          f"redone, closed, and there after a restart ({kept})")


@phase("58")
def tape_page_phase(sim):
    """the Tape pages driven as a person would, loops, Add and the buttons; its own card"""
    print("== 58: the Tape pages: New, Play, Rec, Track, Loop, Edit, Undo, Setup, Mix down into a voice and onto a track, the buttons, Delete")
    img = lfo_card(sim, 58, [("OLD", lfo_rows(), None)])
    r = Run(sim, img, "58-tape", no_wifi=True)
    state = lambda cmd="": ((r.do(cmd + " state") or th.Result("")).states or [{}])[-1]
    tape = lambda cmd="": state(cmd).get("tape") or {}
    items = ["Play", "Rec", "<<", "Go", "Trk", "Loop", "Edit", "Undo", "Set"]
    at = [0]

    def item(name, then="press wait:300"):
        """the cursor to an item of the Tape page, and a press"""
        d, at[0] = items.index(name) - at[0], items.index(name)
        return (f"{'fwd' if d > 0 else 'bwd'}:{abs(d)} " if d else "") + then

    def heard(cmd, ms):
        res = r.do(f"{cmd} rec:{ms} audio")
        return [(x[0], x[1]) for x in (res.audio[-1][2] if res and res.audio else [])]
    peak = lambda w: max([x[1] for x in w] or [0])
    r.do("wait:1500 idle")
    empty = state("tab:tape idle")
    r.do(f"shot:{OUT}/58-none.png")
    made = tape(f"press wait:300 shot:{OUT}/58-list.png press wait:1500")            # no tape: Play opens the list; New
    page = state().get("menu_name")
    # track 1: voice 1 (a constant 8000) for 2 s, by Setup > Source: Voice 1
    r.do(item("Set") + " press fwd:1 press long wait:300")
    src = tape()
    recs = tape(item("Rec") + " wait:300")
    r.do(f"gate:1=2000 shot:{OUT}/58-rec.png")
    done = tape(item("Play") + " wait:300")
    r.do(item("<<"))
    r.do(item("Play"))
    back = heard("wait:100", 1500)
    r.do(f"shot:{OUT}/58-play.png")
    r.do(item("Play"))
    # the loop: beats 2 to 4 (0.5 s to 1.5 s at 120), set with Move
    r.do(item("<<"))
    r.do(item("Go") + " fwd:1 wait:900 press")
    r.do(item("Loop") + " fwd:4 press wait:300")
    r.do(item("Go") + " fwd:1 wait:900 fwd:1 wait:900 press")
    looped = tape(item("Loop", "press wait:200 fwd:6 press wait:300"))
    r.do(f"shot:{OUT}/58-loop.png")
    # Set start and end: the start a beat on with the end, the end two beats on; a long press changes nothing
    r.do(item("Loop", f"press wait:200 fwd:2 press wait:900 fwd:1 wait:900 shot:{OUT}/58-loop-start.png press"))
    halfway = tape()
    longer = tape(f"fwd:1 wait:900 fwd:1 wait:900 shot:{OUT}/58-loop-end.png press wait:300")
    same = state("press wait:200 fwd:2 press wait:900 fwd:1 wait:900 long wait:300")
    # trim: the start 20 ms on with the end, the end 10 ms back
    trimmed = tape(f"press wait:200 fwd:3 press wait:900 fwd:1 wait:900 fwd:1 wait:900 shot:{OUT}/58-trim.png press bwd:1 wait:900 press wait:300")
    # start at the sound: voice 1 came a moment after Rec
    tape("tape:loop=0/1500 wait:300")
    found = tape(f"press wait:200 fwd:4 wait:300 shot:{OUT}/58-onset.png press wait:500")
    tape("tape:loop=500/1500 wait:300")
    # track 2 is silent; Undo and Redo; mix down into voice 2
    two = tape(item("Trk", f"press wait:200 fwd:1 wait:300 shot:{OUT}/58-track.png press wait:300"))
    un = tape(item("Undo"))
    re_ = tape(item("Edit", f"press wait:300 shot:{OUT}/58-redo.png press wait:300"))      # (after Undo it starts at Redo)
    # Trk: track 1 muted, its level turned meanwhile, and on again; a long press leaves
    quiet = tape(item("Trk", f"press wait:200 fwd:3 press wait:400 shot:{OUT}/58-mute.png"))
    lower = tape("fwd:4 press " + "bwd:1 wait:300 " * 2 + f"shot:{OUT}/58-level.png")
    loud = tape("fwd:1 wait:300 fwd:1 wait:300 press bwd:4 press wait:300")
    r.do("long wait:300")
    # Edit, with track 1: the loop lifted, dropped at 4 s and once more, all undone. Without a loop it is refused
    r.do(item("Trk", "press wait:200 bwd:1 press wait:300"))
    lifted = tape(item("Edit", f"press wait:200 fwd:1 wait:300 shot:{OUT}/58-lift.png press wait:500 shot:{OUT}/58-lifted.png"))
    r.do("tape:seek=4000")
    dropped = tape(f"press wait:300 shot:{OUT}/58-drop.png press wait:500")
    dropped2 = tape(f"press wait:200 press wait:500 shot:{OUT}/58-dropped.png")
    edited = tape(item("Undo", "press wait:300 press wait:300 press wait:300"))
    r.do("tape:loop=off")
    refused = tape(item("Edit", f"press wait:200 bwd:4 wait:300 shot:{OUT}/58-no-loop.png press wait:300"))      # (from Redo)
    r.do("long wait:300")
    tape("tape:loop=500/1500 tape:seek=500 wait:300")
    r.do(item("Trk", "press wait:200 fwd:1 press wait:300"))
    r.do(item("Set") + " fwd:9 press fwd:2 press bwd:1 press wait:3000")
    mixed = state("wait:1500")
    r.do(f"shot:{OUT}/58-setup.png")
    # Mix down to: Track 3, and undone
    onto = tape(f"fwd:1 press fwd:3 press bwd:1 press wait:2500 shot:{OUT}/58-onto.png")
    r.do("tape:undo fwd:1 press bwd:3 press bwd:1 wait:300")
    # Track 1 Level half; the buttons: trigger 1 plays and stops, the voices are silent
    # (Set > Mixer: its first row is the track)
    lev = tape("bwd:6 press wait:300 press " + ("bwd:1 " if two.get("track") == 2 else "") + "press fwd:1 press " + "bwd:1 wait:300 " * 5 + "press")
    sent = tape(f"fwd:2 press fwd:30 press fwd:1 press fwd:10 press wait:300 shot:{OUT}/58-mixer.png")
    kept = state("fwd:1 press fwd:1 press long wait:300")              # another track; a long press: Set
    r.do("fwd:1 press fwd:1 press long wait:300")
    v0 = state()
    r.do(f"long wait:1500 shot:{OUT}/58-main.png tab:tape wait:500")       # (the Play screen: Triggers: tape)
    b1 = tape("gate:1=100 wait:300")
    b2 = tape("gate:2=on wait:300")
    b3 = tape("gate:2=off wait:300")
    b4 = tape("gate:1=100 wait:300")
    # Start: Rec on a trigger (V1 Trigger is not patched: the triggers are the voices' again)
    r.do(item("Set") + " press fwd:1 press fwd:1 press fwd:2 press wait:200")
    r.do(f"shot:{OUT}/58-start.png long wait:300")
    waits = tape(item("Rec"))
    r.do(f"shot:{OUT}/58-waits.png")
    begun = tape("gate:1=300 wait:300")
    ended = tape(item("Play") + " wait:300")
    r.do(item("Undo"))
    # Go: a long press stops the tape, and Go is left (then one more press is Go's again, not the main menu's)
    r.do(item("Play") + " wait:300")
    going = tape(item("Go") + " wait:300")
    r.do("tape:loop=off tape:seek=0")
    jump = [tape("fwd:1 wait:60 fwd:1 wait:60 fwd:1").get("pos_ms", 9999), tape("wait:700").get("pos_ms", 0)]     # 3 beats: 1.5 s
    halted = state("long wait:500")
    # Loop: the next part and back, the tape standing; it stays there for the next press
    r.do("tape:loop=1000/2000 tape:seek=1000 wait:300")
    on = [tape(item("Loop", f"press wait:200 bwd:1 press wait:400 shot:{OUT}/58-part.png")), tape("press wait:400"), tape("bwd:1 press wait:400"), tape("press wait:400")]
    r.do("long wait:300 tape:play")
    r.do("wait:300 " + item("Loop", "press wait:200 press wait:100"))                # (it begins where it was used last)
    soon = tape(f"shot:{OUT}/58-part-waits.png")
    later = tape("wait:1500")
    r.do("long wait:300 " + item("Play"))
    # Set: Count-in 1 bar, Grid 1/2 beat. Go then moves by 0.25 s; Rec counts four beats first
    r.do("tape:loop=off tape:seek=0 " + item("Set") + f" press fwd:1 press fwd:1 press fwd:1 press fwd:2 press fwd:1 press wait:200 shot:{OUT}/58-grid.png long wait:300")
    half = tape(item("Go") + f" fwd:3 wait:600 shot:{OUT}/58-half.png press wait:200")
    counts = tape(item("Rec") + f" wait:900 shot:{OUT}/58-count.png")
    counted = tape("wait:1500")
    r.do(item("Play") + " wait:500 " + item("Undo") + " " + item("Set") + " press bwd:1 press bwd:2 press bwd:1 press wait:200 long wait:300")
    r.do(item("Set") + " fwd:4 idle")
    left = tape("long wait:300 long wait:300 tab:main")
    r.finish()
    r = Run(sim, img, "58-tape-2", no_wifi=True)                                    # it is opened again with the page
    r.do("wait:1500 idle")
    shut = tape()
    again = tape("tab:tape wait:1500")
    at[0] = 0
    r.do(item("Set") + " bwd:1 press wait:300")
    r.do(f"bwd:3 shot:{OUT}/58-rename.png press wait:300 type:b shot:{OUT}/58-name.png key:save wait:1500")
    named = state()
    at[0] = items.index("Set")
    # Set > Tracks: 1+2 a stereo pair, when the row is released; a take has a clip a side; Undo takes both
    r.do("tab:tape wait:300 " + item("Set") + " bwd:1 press fwd:1 wait:200")
    turning = tape()
    r.do(f"press wait:800 shot:{OUT}/58-tracks.png fwd:1 long wait:300")
    pair = tape(f"tape:rec tape:play wait:1000 tape:stop wait:500 shot:{OUT}/58-pair.png")
    unpaired = tape("tape:undo wait:300")
    r.do("tab:tape wait:300 " + item("Set") + " press wait:300")
    gone = tape(f"bwd:1 shot:{OUT}/58-delete.png press wait:200 press wait:1500")
    r.do(f"shot:{OUT}/58-deleted.png")
    r.finish()
    d = export(sim, img, "card-58")
    check(turning.get("stereo") == 0 and pair.get("stereo") == 1 and pair.get("track") == 1 and pair.get("clips") == turning.get("clips", 0) + 2 and pair.get("undo") == turning.get("undo", 0) + 1
          and unpaired.get("clips") == turning.get("clips") and unpaired.get("stereo") == 1, f"Set > Tracks: 1+2 stereo: a take is a clip a side, one step for Undo "
          f"({[[t.get(k) for k in ('stereo', 'track', 'clips', 'undo')] for t in (turning, pair, unpaired)]})")
    check(empty.get("menu_name") == "tape" and not (empty.get("tape") or {}).get("open") and made.get("name") == "TAPE_01" and page == "tape",
          f"no tape: the list; New makes TAPE_01 ({empty.get('menu_name')}, {made}, {page})")
    check(src.get("source") == "voice1" and recs.get("recording") is True and recs.get("playing") is True, f"Setup > Source; Rec starts both ({src.get('source')}, {recs})")
    check(done.get("clips") == 1 and not done.get("playing") and not done.get("recording"), f"Play stops both ({done})")
    check(peak(back) > 7800, f"heard again ({peak(back)})")
    check(looped.get("loop") is True and abs(looped.get("loop_in_ms", 0) - 500) < 3 and abs(looped.get("loop_out_ms", 0) - 1500) < 3, f"In and Out on the beat ({looped})")
    ms = lambda t: (t.get("loop_in_ms", 0), t.get("loop_out_ms", 0))
    near = lambda t, a, b: t.get("loop") is True and abs(ms(t)[0] - a) < 3 and abs(ms(t)[1] - b) < 3
    check(near(halfway, 500, 1500) and near(longer, 1000, 3000) and near(same.get("tape") or {}, 1000, 3000) and same.get("menu_name") == "tape",
          f"Set start and end ({ms(halfway)}, {ms(longer)}); a long press leaves it ({ms(same.get('tape') or {})}, {same.get('menu_name')})")
    check(100 < ms(found)[0] < 1200 and abs(ms(found)[1] - ms(found)[0] - 1500) < 3, f"the loop starts at the sound ({ms(found)})")
    check(near(trimmed, 1020, 3010), f"trimmed by 10 ms ({ms(trimmed)})")
    check(jump[0] < 1500 and 1500 <= jump[1] < 3500, f"Go while it plays: one jump, after the turning ({jump})")
    check(going.get("playing") is True and not (halted.get("tape") or {}).get("playing") and halted.get("menu_name") == "tape",
          f"a long press in Go stops the tape ({going.get('playing')}, {(halted.get('tape') or {}).get('playing')}, {halted.get('menu_name')})")
    check(waits.get("for_trigger") is True and waits.get("waiting") is True and not waits.get("recording") and not waits.get("playing")
          and begun.get("recording") is True and begun.get("playing") is True and not ended.get("playing"), f"Start: Rec waits for a trigger, and the tape with it ({waits}, {begun})")
    check(two.get("track") == 2 and un.get("clips") == 0 and un.get("redo") == 1 and re_.get("clips") == 1, f"Track, Undo, Redo ({two.get('track')}, {un.get('clips')}, {re_.get('clips')})")
    first = lambda t: (t.get("mix") or [{}])[0]
    check(first(quiet).get("mute") is True and first(quiet).get("level") == 100 and first(lower).get("mute") is True and first(lower).get("level") == 98
          and first(loud).get("mute") is False and first(loud).get("level") == 100 and loud.get("track") == 2, f"Trk: a track muted, its level kept and turned ({first(quiet)}, {first(lower)}, {first(loud)})")
    check(lifted.get("track") == 1 and abs(lifted.get("held_ms", 0) - 1000) < 3 and lifted.get("clips") == 2 and abs(dropped.get("pos_ms", 0) - 5000) < 3 and dropped.get("clips") == 3
          and abs(dropped2.get("pos_ms", 0) - 6000) < 3 and dropped2.get("clips") == 4, f"Edit: lifted and dropped twice ({lifted.get('held_ms')}, {[t.get('clips') for t in (lifted, dropped, dropped2)]}, {dropped2.get('pos_ms')} ms)")
    check(edited.get("clips") == 1 and refused.get("clips") == 1 and refused.get("redo") == edited.get("redo") == 3, f"undone; no loop, nothing lifted ({edited.get('clips')}, {refused.get('redo')})")
    check(onto.get("mixed_track") == 3 and onto.get("mixed") == "" and onto.get("undo", 0) > 0, f"the loop mixed onto track 3 ({onto.get('mixed_track')})")
    raw = find(d, "USR/TAPE_0001.RAW")
    check((mixed.get("tape") or {}).get("mixed") == "TAPE_0001" and raw is not None and abs(os.path.getsize(raw) - 44100 * 4) < 200
          and "TAPE_0001" in json.dumps(mixed.get("slots")), f"the loop mixed down, in voice 2's slot ({(mixed.get('tape') or {}).get('mixed')}, {mixed.get('slots')})")
    check((lev.get("mix") or [{}])[0].get("level") == 95, f"the level ({lev.get('mix')})")
    of = lambda t: [[m.get(k) for k in ("level", "delay_send", "reverb_send")] for m in (t.get("mix") or [{}, {}])[:2]]
    check(of(sent) == [[95, 30, 10], [100, 0, 0]] and of(kept.get("tape") or {}) == of(sent) and kept.get("menu_name") == "tape_setup",
          f"Set > Mixer: Delay Send 30, Reverb Send 10, of that track alone ({of(sent)}, {kept.get('menu_name')})")
    check(b1.get("playing") is True and b2.get("recording") is True and b3.get("recording") is False and b3.get("playing") is True and not b4.get("playing"),
          "Buttons: Tape: 1 plays, 2 records while down, 1 stops")
    check(left.get("open") is True and not shut.get("open") and again.get("name") == "TAPE_01" and again.get("clips", 0) >= 1
          and (again.get("mix") or [{}])[0].get("level") == 95, f"left, it stays open; after a restart the page opens it again ({again})")
    check(all(near(t, a, a + 1000) and abs(t.get("pos_ms", 0) - a) < 3 for t, a in zip(on, (2000, 3000, 2000, 1000))),
          f"Loop: the next part and the ones before ({[(ms(t), t.get('pos_ms')) for t in on]})")
    check(soon.get("part_waits") is True and near(soon, 0, 1000) and ms(later) == ms(soon) and later.get("part_waits") is False and later.get("playing") is True
          and ms(later)[0] <= later.get("pos_ms", 0) < ms(later)[1], f"while it plays the part waits for the loop ({ms(soon)}, {soon.get('part_waits')}; {ms(later)}, {later.get('pos_ms')} ms)")
    check(abs(half.get("pos_ms", 0) - 750) < 3, f"Grid 1/2 beat: Go by 0.25 s ({half.get('pos_ms')} ms)")
    check(counts.get("counting") is True and counts.get("count") in (1, 2, 3) and not counts.get("playing") and counted.get("recording") is True and counted.get("counting") is False,
          f"Count-in: Rec counts a bar first ({counts.get('count')}, {counted.get('recording')})")
    check((named.get("tape") or {}).get("name") == "TAPE_01b" and named.get("menu_name") == "tape" and find(d, "TAPE/TAPE_01b/POOL.RAW") is None
          and json.load(open(find(d, "CONFIG.JSN")))["settings"].get("tape", {}).get("grid") == "beat", f"renamed ({(named.get('tape') or {}).get('name')}, {named.get('menu_name')})")
    check(not gone.get("open") and gone.get("error") == "ok" and find(d, "TAPE/TAPE_01/POOL.RAW") is None and find(d, "TAPE/TAPE_01/TAPE.JSN") is None,
          f"deleted ({gone})")


@phase("40")
def broken_card_phase(sim):
    """what a power cut, a broken-off upload or a damaged bank leaves on the card (its own cards)"""
    print("== 40: interrupted saves and uploads, damaged banks, a loop shorter than one buffer")
    base = os.path.join(HERE, "ci-card")

    def card(name, files=(), settings=None, config=True, voice1=None):
        d, img = os.path.join(OUT, "card-" + name), os.path.join(OUT, name + ".img")
        shutil.rmtree(d, ignore_errors=True)
        shutil.copytree(base, d, ignore=shutil.ignore_patterns("README.md"))
        path = os.path.join(d, "CONFIG.JSN")
        cfg = json.load(open(path))
        cfg["settings"].update(settings or {})
        if voice1:
            cfg["slots"][0].update(name=voice1, file=f"/USR/{voice1}.RAW")
        text = json.dumps(cfg)
        with open(path, "w") as f:
            f.write(text)
        for rel, data in dict(files).items():
            os.makedirs(os.path.dirname(os.path.join(d, rel)), exist_ok=True)
            with open(os.path.join(d, rel), "wb") as f:
                f.write(data if isinstance(data, bytes) else data.encode())
        if not config:              # cut between removing the old file and renaming the new one
            os.rename(path, path + ".NEW")
        compare.make_card(sim, d, img)
        return img

    def config_of(img):
        return json.load(open(find(export(sim, img, "card-out"), "CONFIG.JSN")))["settings"]

    mine = {"ssid": "HomeNet", "passwd": "secret", "apikey": "KEY123"}
    kept = lambda c: all(c.get(k) == v for k, v in mine.items())
    bank = lambda *presets: json.dumps({"bank": list(presets)})
    good_bank = bank({"presetName": "Init", "paramData": {"voiceParameters": []}})

    # power cuts
    img = card("40-cut1", {"BANKS/MYBANK.JSN.NEW": good_bank, "USR/PART.UPL": b"\1" * 4000,
                           "USR/DONE.UPN": b"\2" * 4000, "USR/DONE.RAW": b"\1" * 400}, mine, config=False)
    Run(sim, img, "40-cut1", ["wait:1500 idle state"], no_wifi=True)
    check(kept(config_of(img)), "power cut just before a save's last step: the settings are all there")
    d = os.path.join(OUT, "card-out")
    done = find(d, "USR/DONE.RAW")
    check(find(d, "BANKS/MYBANK.JSN") is not None, "the same with a bank")
    check(done is not None and open(done, "rb").read() == b"\2" * 4000, "and with an upload that was complete: it is in place")
    left = [f for _, _, fs in os.walk(d) for f in fs if f.upper().endswith((".NEW", ".UPL", ".UPN"))]
    check(not left and find(d, "USR/PART.RAW") is None, f"nothing is left over, a part of an upload is no sound {left or ''}")
    img = card("40-cut2", {"CONFIG.JSN.NEW": '{"slots": [{"na'}, mine)
    Run(sim, img, "40-cut2", ["wait:1500 idle state"], no_wifi=True)
    check(kept(config_of(img)) and find(os.path.join(OUT, "card-out"), "CONFIG.JSN.NEW") is None,
          "power cut while a save is written: the settings from before are kept")

    # uploads over a sound
    old, new = tone_raw(440, 0.5), tone_raw(880, 0.3)
    img = card("40-up", {"USR/KICK.RAW": old, "USR/KICK.PKS": b"old peaks", "USR/HELD.RAW": old}, voice1="HELD")
    r = Run(sim, img, "40-up")
    r.do("wait:2000 idle")
    names = lambda: {s.get("name"): s for s in (web_json("GET", "/api/sounds")[1] or {}).get("sounds", [])}
    before = names()
    with socket.create_connection(("127.0.0.1", HTTP_PORT)) as c:
        c.sendall(b"PUT /drop_sample HTTP/1.1\r\nHost: x\r\nName: KICK\r\nContent-Length: 200000\r\n\r\n" + b"\2" * 5000)
        time.sleep(0.5)
    time.sleep(1)
    after = names()
    broken = export(sim, img, "card-40-broken")     # (the card as it is now; the run goes on)
    code_held = web("PUT", "/drop_sample", new, {"Name": "HELD"})[0]
    code_new = web("PUT", "/drop_sample", new[:-2], {"Name": "KICK"})[0]     # (padded to whole frames)
    r.do("state")
    r.finish()
    check("KICK" in before and "KICK" in after, f"an upload over KICK that breaks off: KICK is still listed ({sorted(after)})")
    p = find(broken, "USR/KICK.RAW")
    check(p is not None and open(p, "rb").read() == old, "and it is the sound from before")
    d = export(sim, img, "card-40-up")
    p = find(d, "USR/KICK.RAW")
    check(code_new == 200 and p is not None and open(p, "rb").read() == new[:-2] + b"\0\0", f"a whole upload replaces it ({code_new})")
    check(find(d, "USR/KICK.PKS") is None, "the old sound's waveform is gone")
    check(code_held == 500 and open(find(d, "USR/HELD.RAW"), "rb").read() == old, f"a sound in a slot is refused, and kept ({code_held})")
    check(find(d, "USR/KICK.UPL") is None and find(d, "USR/HELD.UPL") is None, "no parts are left")

    # a sample that plays goes before uploads and WAV downloads
    img = card("40-playing", {"USR/KICK.RAW": tone_raw(440, 60)}, voice1="KICK")
    r = Run(sim, img, "40-playing")
    r.do("wait:2000 idle")
    playing = lambda: (web_json("GET", "/api/info")[1] or {}).get("playing")


    def stopped():
        """the gate off, and the release over"""
        r.do("gate:1=off wait:200")
        for _ in range(60):
            if playing() is False:
                return True
            r.do("wait:200")
        return False
    quiet = playing()
    r.do("gate:1=on wait:300")
    loud = playing()
    wav_no, why = web("GET", "/api/sounds/wav?name=KICK")
    up_no = web("PUT", "/drop_sample", new, {"Name": "LATE"})[0]
    listed = web_json("GET", "/api/sounds")[0]
    ended = stopped()
    up_yes = web("PUT", "/drop_sample", new, {"Name": "LATER"})[0]
    wav_yes, w = web("GET", "/api/sounds/wav?name=LATER")

    def interrupted(name, hold_ms):
        """an upload under way when the gate goes high for hold_ms: (its status, the seconds it took)"""
        with socket.create_connection(("127.0.0.1", HTTP_PORT), timeout=40) as c:
            c.sendall(f"PUT /drop_sample HTTP/1.1\r\nHost: x\r\nName: {name}\r\nContent-Length: {len(new)}\r\n\r\n".encode() + new[:8192])
            time.sleep(0.5)
            r.do("gate:1=on wait:300")
            t = time.time()
            try:
                c.sendall(new[8192:])
                if hold_ms:
                    r.do(f"wait:{hold_ms} gate:1=off")
                got = c.recv(200).split()
            except OSError:
                got = []
            return int(got[1]) if len(got) > 1 else 0, time.time() - t
    waited, _ = interrupted("WAITED", 1500)
    stopped()
    given_up, secs = interrupted("GIVENUP", 0)
    again = web_json("GET", "/api/info")[0]
    r.do("gate:1=off state")
    r.finish()
    d = export(sim, img, "card-40-playing")
    # a sound of 1 s whose gate stays high: after its end it needs the card no more
    img = card("40-played", {"USR/SHORT.RAW": tone_raw(440, 1)}, voice1="SHORT")
    r = Run(sim, img, "40-played")
    r.do("wait:2000 idle gate:1=on wait:300")
    during = playing()
    r.do("wait:2500")
    beyond, held = playing(), r.do("state").states[-1]["voices"][0]["reader"]["adsr"]
    r.do("gate:1=off")
    r.finish()
    check(during is True and beyond is False and held != 0, f"a held one-shot past its end no longer counts as playing ({during}, {beyond}, envelope {held})")
    same = lambda n: find(d, f"USR/{n}.RAW") is not None and open(find(d, f"USR/{n}.RAW"), "rb").read() == new
    check(quiet is False and loud is True, f"the page is told whether a sample plays ({quiet}, {loud})")
    check(wav_no == 409 and up_no == 409 and b"playing" in (why if isinstance(why, bytes) else str(why).encode()) and listed == 200,
          f"while one plays: no WAV ({wav_no}), no upload ({up_no}), the list of sounds as ever ({listed})")
    check(up_yes == 200 and wav_yes == 200 and same("LATER"), f"after it both again ({up_yes}, {wav_yes}, stopped {ended})")
    check(waited == 200 and same("WAITED"), f"an upload under way waits for the sample, and is whole ({waited})")
    check(given_up in (409, 0) and 15 < secs < 30 and again == 200, f"for 20 s at the most ({given_up}, {secs:.0f} s)")
    check(all(find(d, f"USR/{n}") is None for n in ("GIVENUP.RAW", "GIVENUP.UPL", "LATE.RAW", "LATE.UPL")), "and leaves no part")

    # banks: as long as the menus allow, and damaged
    wild = {"volume": 7e8, "pitch": "99", "pan": "-99999", "envelope_indices": ["999", None], "adsr_attack": None,
            "play_state_mode": "77", "play_state_loop_end": "65535", "playback_speed": "x"}
    for name, bname, pname, text in (
            ("40-long", "ABCDEFGHIJKLMNO", "TWELVE_CHARS", bank({"presetName": "TWELVE_CHARS", "paramData": {"voiceParameters": []}})),
            ("40-format", "DEFAULT", "%s%n%s%n%s", bank({"presetName": "%s%n%s%n%s", "paramData": {"voiceParameters": []}})),
            ("40-missing", "DEFAULT", "Init", bank({}, {"presetName": 5}, {"presetName": "Init", "paramData": {
                "voiceParameters": [{"volume": "100"}, {}]}})),
            ("40-wild", "DEFAULT", "Init", bank({"presetName": "Init", "paramData": {
                "voiceParameters": [wild, wild], "effectsParameters": {"delay_time": "999999"},
                "modMatrixParameters": [{"amount": "9999", "destination": "-5"}, {"destination": "5000"}]}}))):
        img = card(name, {f"BANKS/{bname}.JSN": text, "USR/TONE.RAW": tone_raw(440, 1)}, {"preset": pname, "bank": bname}, voice1="TONE")
        r = Run(sim, img, name, ["wait:1500 idle state", "rec:600 gate:1=400 audio",
                                 "tab:preset idle press idle press idle fwd:1 idle bwd:1 idle state"], no_wifi=True)
        st = r.states()
        check(bool(st) and st[0].get("preset_now") == pname, f"{name}: starts, on that preset ({st[0].get('preset_now') if st else 'no state'})")
        check(bool(r.audio()) and sounds(r.audio()[0]), f"{name}: a trigger plays the sound")

    # Start at 37.5 %, in a quiet part (33 to 67 %) between loud ones. A voice's first 46 ms
    # used to be the file's own beginning.
    third = lambda amp: tone_raw(440, 0.7, amp)
    img = card("40-start", {"BANKS/DEFAULT.JSN": bank({"presetName": "Init", "paramData": {"voiceParameters": [
                   {"play_state_start": "300"}, {}]}}),
                   "USR/PARTS.RAW": third(20000) + third(4000) + third(20000)}, {"preset": "Init", "bank": "DEFAULT"}, voice1="PARTS")
    r = Run(sim, img, "40-start", no_wifi=True)
    r.do("wait:1500 idle state")
    for _ in range(3):
        r.do("wait:500 rec:200 gate:1=100 audio")
    matrix_set(r, 3, "Voice 1", "V1 Start", 100)
    for cv in (400, 800, 1000):             # Start at 43, 50 and 53 %
        r.do(f"cv:3={cv} wait:500 rec:200 gate:1=100 audio")
    r.finish()
    peaks = [max((row[1] for row in rows), default=0) for rows in r.audio()]
    check(len(peaks) == 6 and all(1000 < p < 4500 for p in peaks), f"Start moved, by the preset and by a CV: only the sound from there on is heard (levels {peaks})")

    # Loop mode, the loop the first 1000 frames (10 periods of 441 Hz, a cosine: turning
    # round at a peak keeps the pitch) of a sound that is silent after them: silence in the recording is what lies outside the loop
    tone = [int(16000 * math.cos(2 * math.pi * i / 100)) for i in range(1000)] + [0] * 79000
    raw = b"".join(struct.pack("<hh", v, v) for v in tone)
    for mode, label in (("1", "Loop"), ("2", "Ping-pong")):
        v = {"play_state_mode": mode, "play_state": mode, "play_state_start": "0", "play_state_loop_start": "0", "play_state_loop_end": "10"}
        img = card("40-loop" + mode, {"BANKS/DEFAULT.JSN": bank({"presetName": "Init", "paramData": {"voiceParameters": [v, v]}}),
                                      "USR/SHORT.RAW": raw}, {"preset": "Init", "bank": "DEFAULT"}, voice1="SHORT")
        r = Run(sim, img, "40-loop" + mode, ["wait:1500 idle state", "gate:1=on wait:300 rec:1000 audio gate:1=off"], no_wifi=True)
        rows = r.audio()[0] if r.audio() else []
        levels = [row[1] for row in rows]
        check(bool(levels) and min(levels) > 0.8 * max(levels) > 100, f"{label}, 23 ms: sounds without gaps (window levels {min(levels, default=0)} to {max(levels, default=0)})")
        check(abs(pitch(rows) - 441) < 12, f"{label}, 23 ms: at its pitch ({pitch(rows)} Hz, 441 expected)")


@phase("41")
def mp3_phase(sim):
    """MP3s with a tag, damaged, empty or with nothing in them, set in a slot from the web page"""
    print("== 41: MP3s with a tag or damage play to their end; one without sound fails and leaves no RAW")
    base = os.path.join(HERE, "ci-card")
    src = os.path.join(base, "POOL")
    m = open(os.path.join(src, "578526.MP3"), "rb").read()
    q = m.index(m[:2], len(m) // 4)         # a frame's start
    sounds_41 = {
        "701": b"ID3\3\0\0" + bytes([0, 0, 5000 >> 7, 5000 & 127]) + bytes(5000) + m,
        "702": m[:q] + b"\x55" * 200 + m[q + 200:],
        "703": m[:q] + bytes(b & 0x0f if i % 3 == 2 else b for i, b in enumerate(m[q:q + 3000])) + m[q + 3000:],
        "704": b"\x55" * 6000,
        "705": b""}
    d = os.path.join(OUT, "card-41-in")
    shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(base, d)
    for sid, data in sounds_41.items():
        with open(os.path.join(d, "POOL", sid + ".MP3"), "wb") as f:
            f.write(data)
        shutil.copy(os.path.join(src, "578526.JSN"), os.path.join(d, "POOL", sid + ".JSN"))
    img = os.path.join(OUT, "card-41.img")
    compare.make_card(sim, d, img)
    r = Run(sim, img, "41-mp3")
    r.do("wait:2500 idle")
    got = {}
    for sid in sounds_41:
        code, _ = web("POST", f"/api/slots?slot=1&kind=freesound&name={sid}")
        j = {}
        for _ in range(100):
            time.sleep(0.1)
            j = web_json("GET", "/api/slots")[1] or {}
            if not j.get("decoding"):
                break
        got[sid] = (code, j.get("failed"), (j.get("slots") or [None])[0])
        if sid == "702":
            r.do("rec:800 gate:1=600 audio")
    # the page asks for the slots all the time while they are set: each change is stored
    asking = [True]

    def ask():
        while asking[0]:
            web("GET", "/api/slots")
    askers = [threading.Thread(target=ask) for _ in range(3)]
    for t in askers:
        t.start()
    stored = []
    for k in range(20):
        sid = ("701", "702")[k % 2]
        code, _ = web("POST", f"/api/slots?slot=1&kind=freesound&name={sid}")
        stored.append(code == 200 and ((web_json("GET", "/api/slots")[1] or {}).get("slots") or [None])[0] == sid)
    asking[0] = False
    for t in askers:
        t.join()
    r.finish()
    want = expected_raw_frames(os.path.join(src, "578526.MP3"))
    out = export(sim, img, "card-41")
    n = {sid: raw_frames(out, sid) for sid in sounds_41}
    check(got["701"] == (200, False, "701") and n["701"] == want and raw_rate(out, "701") == OUT_RATE,
          f"an ID3 tag of 5000 bytes: decoded, all of it ({got['701']}, {n['701']} of {want} frames)")
    check(got["702"] == (200, False, "702") and want - 2600 < n["702"] <= want and bool(r.audio()) and sounds(r.audio()[0]),
          f"200 damaged bytes from a frame's start on: the sound goes on after them, and plays ({got['702']}, {n['702']} of {want} frames)")
    check(got["703"][:2] == (200, False) and want // 2 < n["703"] <= want,
          f"3000 damaged bytes with false frame starts: the rest plays ({got['703']}, {n['703']} of {want} frames)")
    check(got["704"][:2] == (200, True) and got["705"][0] == 404 and "704" != got["704"][2] and n["704"] == n["705"] == -1,
          f"no MP3 sound in it: says it failed; an empty file: refused; no RAW file ({got['704']}, {got['705']}, {n['704']}, {n['705']})")
    check(all(stored), f"slots set while the page keeps asking for them: each one stored ({sum(stored)} of {len(stored)})")


AMP = 8192                       # the test tone's peak


def input_frames(n):
    """n frames of the test tone: 440 Hz left, 1000 Hz right"""
    return b"".join(struct.pack("<hh", int(AMP * math.sin(2 * math.pi * 440 * i / 44100)),
                                int(AMP * math.sin(2 * math.pi * 1000 * i / 44100))) for i in range(n))


def input_tone():
    """a WAV file for the audio input: the test tone, 1 s"""
    tone = os.path.join(OUT, "input-tone.wav")
    with open(tone, "wb") as f:
        n = 44100
        f.write(b"RIFF" + struct.pack("<I", 36 + 4 * n) + b"WAVEfmt " +
                struct.pack("<IHHIIHH", 16, 1, 2, 44100, 44100 * 4, 4, 16) + b"data" + struct.pack("<I", 4 * n))
        f.write(input_frames(n))
    return tone


def level(rec):
    """median RMS and pitch of the left and right channel"""
    rows = rec[1:-1] or rec     # without the edge windows
    med = lambda v: sorted(v)[len(v) // 2]
    return (med([w[1] for w in rows]), med([w[2] for w in rows]),
            med([w[4] for w in rows]), med([w[5] for w in rows]))


def near(v, want, tol=0.03):
    return abs(v - want) <= tol * want


def near_hz(v, want):
    # pitches are counted zero crossings per 50 ms window: a window holds one fewer by
    # where it starts (22 or 21 of 440 Hz: 440 or 420 Hz; 50 or 49 of 1000 Hz), so a
    # pitch is near within one crossing a window (20 Hz) or 3 %
    return abs(v - want) <= max(0.03 * want, 20.5)


def read_raw(path):
    data = open(path, "rb").read()
    v = struct.unpack("<%dh" % (len(data) // 2), data)
    return v[0::2], v[1::2]


def zc_hz(x):
    return round(sum(1 for i in range(1, len(x)) if x[i - 1] < 0 <= x[i]) * OUT_RATE / max(len(x), 1))


def rms_of(x):
    return math.sqrt(sum(v * v for v in x) / max(len(x), 1))


def peaks_of_raw(path, block=512):
    L, R = read_raw(path)
    out = []
    for b in range(0, len(L), block):
        lo = min(min(L[b:b + block]), min(R[b:b + block]))
        hi = max(max(L[b:b + block]), max(R[b:b + block]))
        out.append((lo, hi))
    return len(L), out


def read_pks(path):
    data = open(path, "rb").read()
    if data[:4] != b"PKS1":
        return None
    frames, block, n = struct.unpack("<III", data[4:16])
    v = struct.unpack("<%dh" % (2 * n), data[16:16 + 4 * n])
    return frames, list(zip(v[0::2], v[1::2]))


REC_ROWS = {"source": 1, "start": 2, "max_s": 5, "then_slot": 6}


def rec_set(r, key, want):
    """turns a Rec row until the setting is want (from the Rec page's top), then releases it"""
    row = REC_ROWS[key]
    st = r.last(f"tab:rec idle fwd:{row} press idle")
    for _ in range(12):
        if (st.get("recorder") or {}).get(key) == want:
            break
        st = r.last("fwd:1 idle" if key != "max_s" else "bwd:1 idle")
    r.do("press idle")
    return (st.get("recorder") or {}).get(key) == want


def record(r, cmd):
    """Record pressed, cmd, then waits until it is saved: (the recorder's state, the slots)"""
    st = r.last(f"tab:rec idle press {cmd}")
    for _ in range(40):
        if (st.get("recorder") or {}).get("state") in ("done", "error", "idle"):
            break
        st = r.last("wait:250")
    return st.get("recorder") or {}, [x.get("name") for x in st.get("slots") or []]


def audio_of(d, rs):
    """a take's left and right samples; d: the card's contents, rs: the recorder's state"""
    f = find(d, f"USR/{rs.get('name')}.RAW") if rs.get("name") else None
    return read_raw(f) if f else ([], [])


@phase("1")
def boot_phase(sim):
    print("== 1: boot with an old RAW and a missing RAW")
    img = card_image(sim, "1")
    r = Run(sim, img, "1-boot", ["wait:2500 idle state",
                                 "rec:800 gate:1=400 audio", "rec:800 gate:2=400 audio"])
    check(r.logged("Voice 1 cannot play /RAW/610124.RAW"), "missing RAW: logged, voice 1 plays silence")
    s = r.states()
    check(bool(s) and s[0]["slots"][1]["name"] == "610124", "missing RAW: slot 2 still names 610124")
    rec = r.audio()
    check(len(rec) == 2 and sounds(rec[0]) and abs(pitch(rec[0]) - 919) < 40,
          f"old RAW plays slow: 1 kHz at 48 kHz sounds at {pitch(rec[0]) if rec else '?'} Hz (918.75 expected)")
    check(len(rec) == 2 and not sounds(rec[1]), "missing RAW: slot 2 is silent")
    r = Run(sim, img, "1-early", ["state", "wait:100 state", "wait:200 state", "wait:2500 idle state"])
    s = r.states()
    check(len(s) == 4 and s[3].get("menu_name") == "main", f"the state can be asked for from the first moment on ({len(s)} of 4)")


@phase("2")
def redecode_phase(sim):
    print("== 2: choose 578526 for slot 1 again: decoded again, converted")
    img = card_image(sim, "2")
    want48 = expected_raw_frames(os.path.join(HERE, "ci-card", "POOL", "578526.MP3"))
    r = Run(sim, img, "2-redecode")
    r.do("wait:2500 idle")
    chosen = choose_for_slot(r, 1, "fs", "578526")
    r.do("rec:800 gate:1=400 audio")
    r.finish()
    check(chosen[0], f"578526 chosen for slot 1 ({chosen[1] or 'each screen as expected'})")
    check(r.logged("578526 is 48000 Hz and was decoded without conversion: decoding again"), "old RAW detected")
    check(r.logged("Voice 0 lets go of /RAW/578526.RAW"), "voice 0 lets go of the file first")
    check(r.logged("Converting 48000 Hz to 44100 Hz"), "converted from 48 kHz")
    check(r.audio() and sounds(r.audio()[0]), "slot 1 plays the new RAW")
    d = export(sim, img, "card-2")
    check(raw_frames(d, "578526") == want48, f"578526.RAW has {raw_frames(d, '578526')} frames ({want48} expected)")
    check(raw_rate(d, "578526") == OUT_RATE, "578526.JSN is marked raw_rate 44100")


@phase("3")
def decoded_phase(sim):
    print("== 3: choose it again: not decoded again; slot 2: 610124 (44.1 kHz mono, RAW missing)")
    img = card_image(sim, "3")
    want48 = expected_raw_frames(os.path.join(HERE, "ci-card", "POOL", "578526.MP3"))
    want44 = expected_raw_frames(os.path.join(HERE, "ci-card", "POOL", "610124.MP3"))
    r = Run(sim, img, "3-first")
    r.do("wait:2500 idle")
    first = choose_for_slot(r, 1, "fs", "578526")
    r.finish()
    check(first[0] and r.logged("Decode MP3"), f"578526 is decoded the first time ({first[1] or 'as expected'})")
    r = Run(sim, img, "3a-again")
    r.do("wait:2500 idle")
    chosen = choose_for_slot(r, 1, "fs", "578526")
    r.do("state")
    r.finish()
    check(chosen[0], f"578526 chosen for slot 1 again ({chosen[1] or 'each screen as expected'})")
    check(not r.logged("Decode MP3"), "578526 is not decoded again")
    s = r.states()
    check(bool(s) and s[-1]["slots"][0]["name"] == "578526", "slot 1 still names 578526")
    r = Run(sim, img, "3b-slot2")
    r.do("wait:2500 idle")
    chosen = choose_for_slot(r, 2, "fs", "610124")
    r.do("rec:800 gate:2=400 audio")
    r.finish()
    check(chosen[0], f"610124 chosen for slot 2 ({chosen[1] or 'each screen as expected'})")
    check(r.logged("Decode MP3"), "610124 is decoded (its RAW is missing)")
    check(not r.logged("Converting"), "44.1 kHz is not converted")
    check(r.audio() and sounds(r.audio()[0]), "slot 2 plays 610124 now")
    d = export(sim, img, "card-3")
    check(raw_frames(d, "610124") == want44, f"610124.RAW has {raw_frames(d, '610124')} frames ({want44} expected)")
    check(raw_frames(d, "578526") == want48, "578526.RAW unchanged")


@phase("5")
def network_phase(sim):
    print("== 5: web page, REST API, freesound search and download (a fake freesound), upload")
    img = card_image(sim, "5")
    want48 = expected_raw_frames(os.path.join(HERE, "ci-card", "POOL", "578526.MP3"))
    r = Run(sim, img, "5-network")
    r.do("wait:2500 idle")
    code, body = web("GET", "/")
    sent, body = len(body), gzip.decompress(body) if body[:2] == b"\x1f\x8b" else b""
    with open(os.path.join(HERE, "../../components/rest-api/html/index.html"), "rb") as f:
        check(code == 200 and body == f.read() and sent > 2 * 2800,
              f"GET /: the web page, whole and compressed: it goes out in pieces ({code}, {sent} of {len(body)} bytes)")
    code, j = web_json("GET", "/api/info")
    check(code == 200 and j and j.get("version", "").endswith("-sim") and j.get("card_size", 0) > j.get("card_free", -1) > 0
          and j.get("ip") == "127.0.0.1" and j.get("ssid") and isinstance(j.get("rssi"), int),
          f"GET /api/info: the page's status line (version, card space, network): {code} {j}")
    code, j = web_json("GET", "/api/state")
    check(code == 200 and j == {"receive_mode": False}, f"GET /api/state: {code} {j}")
    check(web("GET", "/nope")[0] == 404, "an unknown path: 404")
    check(web("POST", "/", b"")[0] == 405, "a known path with another method: 405")
    code, j = web_json("GET", "/api/freesound/search?q=snare&tag=1")
    check(code == 200 and j and [x["id"] for x in j["results"]] == [FAKE.SOUND],
          f"search: {code} {j}")
    check(bool(j) and j["results"][0].get("preview") == f"https://cdn.freesound.org/previews/{FAKE.SOUND}-lq.mp3",
          "a result has its low-quality preview link, for the page's player")
    check(any(p == "/apiv2/search/" and ok for p, ok in FAKE.requests), "search sent the card's API key")

    def download(sid):
        code, j = web_json("POST", f"/api/freesound/download?id={sid}")
        if code != 202:
            return code, j
        for _ in range(150):
            time.sleep(0.2)
            code, j = web_json("GET", "/api/freesound/status")
            if j and j.get("state") in ("done", "failed"):
                break
        return code, j
    code, j = download(FAKE.SOUND)
    check(j and j.get("state") == "done" and j.get("progress") == 100, f"download of {FAKE.SOUND}: {j}")
    FAKE.cut = True
    code, j = download(FAKE.SOUND)
    FAKE.cut = False
    check(j and j.get("state") == "failed", f"downloaded again, it breaks off: {j} (the MP3 already there stays: below)")
    code, j = download(999999)
    check(j and j.get("state") == "failed", f"download of an unknown sound fails: {j}")
    upload = struct.pack("<hh", 1000, -1000) * 4410
    code, body = web("PUT", "/drop_sample", upload,
                      {"Name": "ci upload", "Description": "from ci_test.py", "Tags": "ci"})
    check(code == 200, f"upload of a sample: {code} {body[:80]!r}")
    # the downloaded sound in slot 1: its RAW is made (and converted from 48 kHz) when chosen
    chosen = choose_for_slot(r, 1, "fs", str(FAKE.SOUND))
    check(chosen[0], f"the slot browser lists {FAKE.SOUND}, chosen ({chosen[1] or 'each screen as expected'})")
    r.do("state")
    r.do("rec:800 gate:1=400 audio")
    r.finish()
    s = r.states()
    check(bool(s) and s[-1]["slots"][0]["name"] == str(FAKE.SOUND), f"slot 1 holds {FAKE.SOUND}")
    check(r.logged("Converting 48000 Hz to 44100 Hz"), "the download is converted when chosen")
    check(r.audio() and sounds(r.audio()[0]), "slot 1 plays the download")
    d = export(sim, img, "card-5")
    mp3 = find(d, f"POOL/{FAKE.SOUND}.MP3")
    check(mp3 is not None and open(mp3, "rb").read() == FAKE.mp3, "the downloaded MP3 is on the card, intact")
    check(find(d, f"POOL/{FAKE.SOUND}.UPL") is None, "nothing left of the download that broke off")
    check(raw_frames(d, str(FAKE.SOUND)) == want48, f"its RAW has {raw_frames(d, str(FAKE.SOUND))} frames ({want48} expected)")
    usr = find(d, "USR/ci_upload.RAW")
    check(usr is not None and open(usr, "rb").read() == upload, "the upload is on the card as USR/ci_upload.RAW, intact")
    check(find(d, "USR/ci_upload.JSN") is not None, "with its description USR/ci_upload.JSN")


@phase("5a")
def api_key_phase(sim):
    print("== 5a: the Freesound API key sent from the web page, also while menus hold CONFIG.JSN")
    img = card_image(sim, "5a")

    def config():
        with open(find(export(sim, img, "card-key"), "CONFIG.JSN")) as f:
            return json.load(f)

    def set_key(key):
        code, body = web("PUT", "/api/freesound/key", key.encode(), {"Content-Type": "text/plain"})
        return code

    def search():
        return web("GET", "/api/freesound/search?q=snare")[0]
    # (Settings opened and left once: a new card's CONFIG.JSN has no preset's name yet)
    Run(sim, img, "5a-before", ["wait:2500 idle", "tab:more idle press idle", "long idle"])
    before = config()
    r = Run(sim, img, "5a-key")
    r.do("wait:2500 idle")
    check(web_json("GET", "/api/freesound/key") == (200, {"set": False}), "a new card's placeholder is no API key")
    bad = [set_key(k) for k in ("", "x" * 48, "a b", "key&page=2", "k\n")]
    check(bad == [400] * 5, f"unusable keys are refused ({bad})")
    check(search() == 200, "a refused key changes nothing")
    FAKE.key = "x" * 47
    check(search() == 502, "freesound refuses the old key")
    check(set_key(FAKE.key) == 200 and search() == 200, "a key of 47 characters is saved and used at once")
    check(web_json("GET", "/api/freesound/key") == (200, {"set": True}), "the module says it has a key, not which")
    # Settings open: leaving it writes the CONFIG.JSN it read on entering
    res = r.do("tab:more idle press idle state")
    menu = res.states[-1].get("menu_name") if res and res.states else None
    check(menu == "settings", f"Settings is open ({menu})")
    FAKE.key = "WhileSettingsOpen-1"
    check(set_key(FAKE.key) == 200, "a key sent while Settings is open")
    r.do("long idle")
    check(search() == 200, "is still used after leaving Settings")
    r.finish()
    after = config()
    want = json.loads(json.dumps(before))
    want["settings"]["apikey"] = FAKE.key
    for c in (want, after):                     # leaving Settings also stores these
        for k in ("timezone", "screensaver", "long_press", "preview", "swap_cv67", "voice_start"):
            c["settings"].pop(k, None)
    check(after == want, "and is in CONFIG.JSN, the rest unchanged")
    # a slot's file browser holds it too, and writes it when a sound is chosen
    r = Run(sim, img, "5a-key-browser")
    r.do("wait:2500 idle")
    check(search() == 200, "the key is there after a restart")
    menu = open_sounds(r, 1, "fs").get("menu_name")
    FAKE.key = API_KEY
    check(menu == "slot_filebrowser", f"slot 1's browser is open ({menu})")
    check(set_key(FAKE.key) == 200, "a key sent while a slot's browser is open")
    res = r.do("press wait:500 state")
    menu2 = res.states[-1].get("menu_name") if res and res.states else None
    r.finish()
    check(menu2 == "macro_osc" and config()["settings"]["apikey"] == API_KEY, f"is kept when a sound is chosen ({menu2})")


@phase("5b")
def logo_phase(sim):
    print("== 5b: the boot logo over the web page (PUT, GET, DELETE /api/bootlogo), shown at boot")
    img = card_image(sim, "5b")

    def bmp(w, h, bpp=24, header=40, size_field=None):
        """a BMP as the page makes it (bottom-up, BGR): a colour pattern"""
        row = (w * bpp // 8 + 3) & ~3
        px = bytearray()
        for y in range(h - 1, -1, -1):
            line = bytearray()
            for x in range(w):
                line += bytes([x * 255 // w, y * 255 // h, 255 if (x // 40 + y // 40) % 2 else 0][:3] +
                              ([255] if bpp == 32 else []))
            px += line + bytes(row - len(line))
        size = 54 + len(px)
        return (b"BM" + struct.pack("<IHHI", size_field or size, 0, 0, 54) +
                struct.pack("<IiiHHIIiiII", header, w, h, 1, bpp, 0, len(px), 0, 0, 0, 0) + px)

    logo = bmp(320, 240)
    r = Run(sim, img, "5-logo")
    r.do("wait:2500 idle")
    code, _ = web("GET", "/api/bootlogo")
    check(code == 404, f"no logo at first: GET 404 ({code})")
    refused = []
    for what, body in (("32 bit", bmp(64, 64, bpp=32)), ("a newer header", bmp(64, 64, header=108)),
                       ("a wrong size field", bmp(64, 64, size_field=1000)), ("too large", bmp(400, 240)),
                       ("not a BMP", b"\x89PNG" + bytes(100))):
        code, body = web("PUT", "/api/bootlogo", body, {"Content-Type": "image/bmp"})
        refused.append((what, code, json.loads(body or b"{}").get("error") if body[:1] == b"{" else body[:40]))
    check(all(c == 400 and e for _, c, e in refused), f"pictures the screen cannot show are refused with a reason ({refused})")
    code, _ = web("PUT", "/api/bootlogo", logo, {"Content-Type": "image/bmp"})
    check(code == 200, f"a 320x240 24 bit BMP is accepted ({code})")
    web("PUT", "/api/bootlogo", bmp(64, 64, bpp=32), {"Content-Type": "image/bmp"})
    code, body = web("GET", "/api/bootlogo")
    check(code == 200 and body == logo, "GET returns it, unchanged by a refused upload afterwards")
    # the harness's put and get (any file on the card; over the serial link on the module)
    blob = os.path.join(OUT, "put-test.bin")
    data = bytes((i * 7 + i // 251) & 255 for i in range(70000))
    open(blob, "wb").write(data)
    res = r.do(f"put:/put-test.bin={blob} get:/put-test.bin rm:/put-test.bin")
    got = res.files[0][1] if res and res.files else None
    check(got == data, f"harness put and get: {len(data)} bytes there and back, identical ({len(got or b'')})")
    r.finish()

    r = Run(sim, img, "5-logo-boot")
    res = r.do("wait:1200 shot")                # the logo is shown for 3 s from the display's start
    shot = res.shots[0][1] if res and res.shots else None
    if shot:
        worst = 0
        for y in range(0, 240, 7):
            for x in range(0, 320, 7):
                o = 54 + (239 - y) * 960 + x * 3
                want = (logo[o + 2], logo[o + 1], logo[o])
                got = tuple(shot.rgb[(y * 320 + x) * 3:(y * 320 + x) * 3 + 3])
                worst = max(worst, max(abs(a - b) for a, b in zip(want, got)))
        check(worst <= 4, f"the module shows the logo at boot, pixel for pixel (largest difference {worst})")
    else:
        check(False, "a screenshot during the boot")
    r.do("wait:4000 idle")                     # the web server starts after the logo
    code, _ = web("DELETE", "/api/bootlogo")
    code2, _ = web("GET", "/api/bootlogo")
    code3, _ = web("DELETE", "/api/bootlogo")
    check(code == 200 and code2 == 404 and code3 == 404, f"DELETE removes it ({code}, then GET {code2}, DELETE {code3})")
    r.finish()
    d = export(sim, img, "card-5b")
    check(find(d, "bootlogo.bmp") is None and find(d, "bootlogo.tmp") is None, "no logo or temporary file left")


@phase("6")
def input_phase(sim):
    print("== 6: the audio input (External In), fed a WAV file: 440 Hz left, 1000 Hz right")
    img = card_image(sim, "6")
    tone = input_tone()
    rms = AMP / math.sqrt(2)
    # Main (on Play) -> long: Play -> Effects -> External In; "EXTIN Active" selected and on
    EXTIN_ON = "press fwd:2 press fwd:1 press press fwd:1 press"
    r = Run(sim, img, "6-input", audio_in=tone)
    r.do("wait:2500 idle")
    r.do("rec:500 audio")
    r.do(EXTIN_ON + " state")
    r.do("rec:500 audio")
    r.do("fwd:1 press bwd:50 press")         # Volume 100 % -> 50 %
    r.do("rec:500 audio")
    r.do("fwd:1 press bwd:64 press")         # Pan centre -> half left (right at 50 %)
    r.do("rec:500 audio")
    r.finish()
    s, a = r.states(), r.audio()
    check(bool(s) and s[-1]["menu_name"] == "external_in", "the menus reach External In")
    check(len(a) == 4, f"four recordings ({len(a)})")
    if len(a) == 4:
        off, on, vol, pan = (level(x) for x in a)
        check(off[0] == 0 and off[1] == 0, f"External In off: silence (RMS {off[0]}, {off[1]})")
        check(near(on[0], rms) and near(on[1], rms) and near_hz(on[2], 440) and near_hz(on[3], 1000),
              f"on: the input at unity gain (RMS {on[0]}, {on[1]}; {rms:.0f} expected), "
              f"440 Hz left, 1000 Hz right ({on[2]}, {on[3]})")
        check(near(vol[0], rms / 2) and near(vol[1], rms / 2),
              f"volume 50 %: half the level (RMS {vol[0]}, {vol[1]}; {rms / 2:.0f} expected)")
        check(near(pan[0], rms / 2) and near(pan[1], rms / 4),
              f"pan half left: right at half (RMS {pan[0]}, {pan[1]}; {rms / 2:.0f}, {rms / 4:.0f} expected)")


@phase("7")
def record_phase(sim):
    print("== 7: recording (Rec menu) from the input: press, gate and threshold starts, mono, "
          "maximum length, playback")
    img = card_image(sim, "7")
    tone = input_tone()
    rms = AMP / math.sqrt(2)

    # Rec menu rows: 0 Record, 1 Source, 2 Start, 3 Threshold, 4 Format, 5 Max length, 6 Edit; a
    # press on Record starts/stops, on the others it edits (encoder) and a press ends that
    r = Run(sim, img, "7-record", audio_in=tone)
    r.do("wait:2500 idle")
    r.do("fwd:2 press idle state")                               # main -> Rec
    r.do("press wait:1500 press wait:600 state")                # 1: press, 1.5 s, press
    r.do("fwd:2 press fwd:1 press bwd:2")                       # Start: Press -> Gate 0
    r.do("press wait:300 state")                                # armed
    r.do("gate:1=1000 wait:600 state")                          # 2: while the gate is high
    r.do("fwd:2 press fwd:2 press bwd:2")                       # Start: Gate 1 -> Threshold
    r.do("press wait:1000 press wait:600 state")                # 3: the tone (-12 dB) is above -30 dB
    r.do("fwd:3 press fwd:4 press bwd:3")                       # Threshold -30 -> -6 dB
    r.do("press wait:800 state")                                # stays armed: the tone is below
    r.do("press wait:300 state")                                # cancelled: nothing saved
    r.do("fwd:2 press fwd:2 press fwd:2 press fwd:1 press")     # Start: Threshold -> (Play) -> Press; Format -> Mono
    r.do("fwd:1 press bwd:4 press fwd:4")                       # Max length 60 -> 5 s; past Then, Monitor, Edit to Record
    r.do("press wait:6000 state")                               # 4: stops by itself after 5 s
    r.do("long idle state")                                     # back to main: settings saved
    # REC_0001 into slot 1 (main is still on Rec), then play it
    n_rec_states = len(r.states())
    found = choose_for_slot(r, 1, "user", "REC_0001")
    r.do("state")
    r.do("rec:800 gate:1=400 audio")
    r.finish()
    s = r.states()
    recs = [x.get("recorder", {}) for x in s]
    want = [("record", "idle"), ("record", "done"), ("record", "armed"), ("record", "done"),
            ("record", "done"), ("record", "armed"), ("record", "idle"), ("record", "done"), ("main", None)]
    got = [(x["menu_name"], x.get("recorder", {}).get("state")) for x in s[:n_rec_states]]
    check(len(got) == len(want) and all(g[0] == w[0] and (w[1] is None or g[1] == w[1]) for g, w in zip(got, want)),
          f"the recorder's states: {got}")
    names = list(dict.fromkeys(x.get("name") for x in recs if x.get("state") == "done"))
    check(names == ["REC_0001", "REC_0002", "REC_0003", "REC_0004"],
          f"recordings named REC_0001 on ({names})")
    check(found[0], f"REC_0001 chosen for slot 1 in the User browser ({found[1] or 'each screen as expected'})")
    check(bool(s) and s[-1]["slots"][0]["name"] == "REC_0001", "slot 1 holds REC_0001")
    a = r.audio()
    if a and sounds(a[0]):
        pl = level(a[0])
        check(near_hz(pl[2], 440) and near_hz(pl[3], 1000), f"slot 1 plays the recording: 440 Hz left, 1000 Hz right ({pl[2]}, {pl[3]})")
    else:
        check(False, "slot 1 plays the recording")

    d = export(sim, img, "card-7")
    lengths = {}
    for i in range(1, 6):
        f = find(d, f"USR/REC_{i:04d}.RAW")
        lengths[i] = os.path.getsize(f) // 4 / OUT_RATE if f else None
    check(lengths[5] is None and find(d, "USR/REC.TMP") is None,
          "the cancelled recording left no file (no REC_0005, no REC.TMP)")
    check(lengths[1] and 1.4 <= lengths[1] <= 2.0, f"REC_0001: about 1.5 s ({lengths[1]})")
    check(lengths[2] and 0.9 <= lengths[2] <= 1.3, f"REC_0002, the gate: about 1 s ({lengths[2]})")
    check(lengths[3] and 0.9 <= lengths[3] <= 1.5, f"REC_0003, the threshold: about 1 s ({lengths[3]})")
    check(lengths[4] == 5.0, f"REC_0004 stops at the maximum length, 5 s exactly ({lengths[4]})")
    if lengths[1]:
        L, R = read_raw(find(d, "USR/REC_0001.RAW"))
        check(near(rms_of(L), rms) and near(rms_of(R), rms) and near(zc_hz(L), 440) and near(zc_hz(R), 1000),
              f"REC_0001 is the input: RMS {rms_of(L):.0f}, {rms_of(R):.0f} ({rms:.0f}); "
              f"{zc_hz(L)} Hz, {zc_hz(R)} Hz (440, 1000)")
    if lengths[4]:
        L, R = read_raw(find(d, "USR/REC_0004.RAW"))
        check(L == R and near(rms_of(L), AMP / 2),
              f"REC_0004 is mono: both channels the same, the mix (RMS {rms_of(L):.0f}; {AMP / 2:.0f})")
    jsn = find(d, "USR/REC_0004.JSN")
    j = json.load(open(jsn)) if jsn else {}
    check(j.get("id") == "REC_0004" and j.get("frames") == 5 * OUT_RATE and j.get("mono") is True
          and all(k in j for k in ("name", "description", "tags_s", "username", "url", "license")),
          f"REC_0004.JSN describes it, with every key the browser shows ({j})")
    cfg = json.load(open(find(d, "CONFIG.JSN")))
    rec_cfg = cfg.get("settings", {}).get("record")
    check(rec_cfg == {"source": "input", "start": "press", "threshold_db": -6, "mono": True, "max_s": 5,
                     "monitor": False, "then_slot": 0},
          f"the Rec settings are kept in CONFIG.JSN ({rec_cfg})")


@phase("8")
def edit_phase(sim):
    print("== 8: Rec > Edit: the file list, the waveform view, peak files, copies of sounds")
    rec = input_frames(44100)
    img = card_image(sim, "8", dict({f"REC_000{k}": (rec, None) for k in (1, 2, 3, 4)},
                                    ci_upload=(struct.pack("<hh", 1000, -1000) * 4410, None)))
    tone = input_tone()

    r = Run(sim, img, "8-edit", audio_in=tone)
    r.do("wait:2500 idle")
    choose_for_slot(r, 1, "fs", "578526")                       # (decoded: its copy is compared with it)
    r.do("fwd:2 press idle press wait:1000 press wait:600")      # Rec: a new recording, REC_0005
    r.do("bwd:1 press idle state")                              # Edit (the last row): the list
    st_list = r.states()[-1] if r.states() else {}
    found = browse_to(r, "", "REC_0001")
    r.do("press wait:500 idle state")                           # its waveform
    r.do("press bwd:1 press fwd:3 idle state")                  # actions: Turning -> zoom; in 3 times (x8)
    r.do("press press fwd:10 idle state")                       # Turning -> cursor: 10 steps of 2 columns
    r.do("long idle")
    found_up = browse_to(r, "", "ci_upload")                    # an upload: no peak file yet
    r.do("press wait:1000 idle state long idle")
    found_copy = browse_to(r, "", "+ Copy a sound")
    r.do("press idle")
    found_fs = browse_to(r, "", "578526")
    r.do("press wait:1500 idle state")                          # copied: the list, on the copy
    browse_to(r, "", "+ Copy a sound")
    r.do("press idle")
    found_usr = browse_to(r, "", "REC_0001")
    r.do("press wait:1500 idle state")
    r.finish()
    s = r.states()
    br = st_list.get("browser", {})
    check(st_list.get("menu_name") == "rec_files" and br.get("name") == "REC_0005",
          f"Edit opens the list on the new recording ({st_list.get('menu_name')}, {br})")
    check(found and found_up and found_copy and found_fs and found_usr, "the lists show the sounds")
    waves = [x["wave"] for x in s if x.get("menu_name") == "wave" and "wave" in x]
    d = export(sim, img, "card-8")
    f1 = find(d, "USR/REC_0001.RAW")
    frames1 = os.path.getsize(f1) // 4 if f1 else -1
    if len(waves) >= 4:
        w0, wz, wc, wu = waves[:4]
        check(w0["name"] == "REC_0001" and w0["frames"] == frames1 and w0["start"] == 0 and w0["len"] == frames1,
              f"the waveform shows all of REC_0001 ({w0}; {frames1} frames)")
        check(wz["mode"] == "zoom" and wz["len"] == frames1 // 8 and wz["start"] == 0,
              f"zoomed in x8 around the cursor ({wz})")
        check(wc["mode"] == "cursor" and wc["cursor"] == 20 * wz["len"] // 312,
              f"the cursor moved 20 columns ({wc['cursor']}; {20 * wz['len'] // 312})")
        check(wu["name"] == "ci_upload" and wu["frames"] == 4410, f"the upload's waveform ({wu})")
    else:
        check(False, f"four waveform states ({len(waves)})")
    for name in ("REC_0005", "ci_upload"):
        raw, pks = find(d, f"USR/{name}.RAW"), find(d, f"USR/{name}.PKS")
        got = read_pks(pks) if pks else None
        check(raw is not None and got is not None and got == peaks_of_raw(raw),
              f"{name}.PKS holds the RAW's peaks ({'made while recording' if name.startswith('REC') else 'made when opened'})")
    names = [x.get("browser", {}).get("name") for x in s if x.get("menu_name") == "rec_files"]
    check("FS_578526" in names and "REC_0001_2" in names, f"the list goes to each copy ({names[-2:]})")
    fs_raw, fs_copy = find(d, "RAW/578526.RAW"), find(d, "USR/FS_578526.RAW")
    check(fs_copy is not None and open(fs_copy, "rb").read() == open(fs_raw, "rb").read(),
          "the Freesound copy USR/FS_578526.RAW is identical to RAW/578526.RAW")
    jf = find(d, "USR/FS_578526.JSN")
    j = json.load(open(jf)) if jf else {}
    pool = json.load(open(find(d, "POOL/578526.JSN")))
    check(j.get("id") == "FS_578526" and all(j.get(k) == pool.get(k) for k in ("username", "url", "license"))
          and j.get("tags_s") and j.get("copied_from") == "/RAW/578526.RAW",
          f"its JSN keeps the author, URL and license, with the new name and tags_s "
          f"({ {k: j.get(k) for k in ('id', 'username', 'license', 'tags_s')} })")
    u_copy = find(d, "USR/REC_0001_2.RAW")
    check(u_copy is not None and open(u_copy, "rb").read() == open(f1, "rb").read() and find(d, "USR/REC_0001_2.JSN"),
          "the copy of REC_0001 is REC_0001_2, identical, with a JSN")
    check(not [n for n in os.listdir(os.path.dirname(f1)) if n.upper().endswith(".TMP")], "no .TMP files left")


@phase("9")
def slices_phase(sim):
    print("== 9: Rec > Edit: markers, grid, start and end, playing a slice, trimming, auto slices")
    img = card_image(sim, "9", {"REC_0001": (input_frames(66150), None)})
    tone = input_tone()
    rms = AMP / math.sqrt(2)
    # the action list opens on "Play the slice"; entries: 0 Back, 1 Turning, 2 Play, 3 Add,
    # 4 Delete, 5 Start, 6 End, 7-9 Grid 4/8/16, 10-12 Auto few/more/many, 13 Clear,
    # 14 Reset, 15 Trim; it reopens on the last one used
    SNAP = 220

    def col_frame(col, frames):
        return col * frames // 312

    r = Run(sim, img, "9-slices", audio_in=tone)
    r.do("wait:2500 idle")
    found = browse_to(r, "fwd:2 press idle bwd:1 press idle", "REC_0001")
    r.do("press wait:500 idle state")                           # 0: REC_0001, all of it
    r.do("press fwd:5 press idle state")                        # 1: Grid 4
    r.do("fwd:10 idle")                                         # cursor at column 20 (slice 1)
    r.do("press bwd:5 press state rec:300 audio")               # 2: Play the slice
    r.do("wait:500 fwd:10 idle")                                # column 40
    r.do("press fwd:3 press idle state")                        # 3: Set the start
    r.do("fwd:80 idle")                                         # column 200
    r.do("press fwd:1 press idle state")                        # 4: Set the end (drops the third slice)
    r.do("press bwd:2 press idle state")                        # 5: Delete the nearest slice
    r.do("bwd:20 idle")                                         # column 160
    r.do("press bwd:1 press idle state")                        # 6: Add a slice here
    r.do("press fwd:12 press wait:1500 idle state")             # 7: Trim to a new file
    r.do("long idle")
    browse_to(r, "", "REC_0001")
    r.do("press wait:500 idle state")                           # 8: REC_0001 again: its markers kept
    r.do("press fwd:12 press idle state")                       # 9: Reset start and end
    r.do("long idle long idle")
    r.finish()
    s = [x for x in r.states() if x.get("menu_name") == "wave" and "wave" in x]
    check(found, "the list shows REC_0001")
    if len(s) >= 10:
        w = [x["wave"] for x in s[:10]]
        F = w[0]["frames"]
        check(w[0]["name"] == "REC_0001" and w[0]["mark_start"] == 0 and w[0]["mark_end"] == F and w[0]["slices"] == [],
              f"REC_0001 opens without markers ({ {k: w[0][k] for k in ('mark_start', 'mark_end', 'slices')} })")
        g = w[1]["slices"]
        check(len(g) == 3 and all(abs(g[k] - (k + 1) * F // 4) <= SNAP for k in range(3)),
              f"Grid 4: three slices at the quarters, each within 5 ms ({g}; {F} frames)")
        check(w[2]["playing"] and w[2].get("play_pos", -1) < g[0], f"playing the first slice ({w[2].get('playing')}, "
              f"{w[2].get('play_pos')})")
        a = r.audio()
        if a:
            pl = level(a[0])
            check(near(pl[0], rms) and near(pl[1], rms) and near_hz(pl[2], 440) and near_hz(pl[3], 1000),
                  f"the slice sounds at the output, unchanged: RMS {pl[0]}, {pl[1]} ({rms:.0f}); "
                  f"{pl[2]} Hz, {pl[3]} Hz (440, 1000)")
        else:
            check(False, "the slice sounds at the output")
        st = w[3]["mark_start"]
        check(abs(st - col_frame(40, F)) <= SNAP and w[3]["slices"] == g,
              f"the start at the cursor (column 40), within 5 ms ({st}; {col_frame(40, F)})")
        en = w[4]["mark_end"]
        check(abs(en - col_frame(200, F)) <= SNAP and w[4]["slices"] == g[:2],
              f"the end at column 200; the slice after it dropped ({en}; {w[4]['slices']})")
        check(w[5]["slices"] == g[:1], f"the slice nearest the cursor deleted ({w[5]['slices']})")
        added = w[6]["slices"]
        check(len(added) == 2 and added[0] == g[0] and abs(added[1] - col_frame(160, F)) <= SNAP,
              f"a slice added at column 160 ({added})")
        t = w[7]
        check(t["name"] == "REC_0001_T" and t["frames"] == en - st and t["mark_start"] == 0 and t["mark_end"] == en - st
              and t["slices"] == [x - st for x in added],
              f"trimmed to REC_0001_T, opened, the markers moved along ({ {k: t[k] for k in ('name', 'frames', 'slices')} })")
        check(w[8]["name"] == "REC_0001" and w[8]["mark_start"] == st and w[8]["mark_end"] == en and w[8]["slices"] == added,
              "REC_0001's markers are kept")
        check(w[9]["mark_start"] == 0 and w[9]["mark_end"] == F and w[9]["slices"] == added,
              f"Reset start and end: all of it, the slices kept ({w[9]['mark_start']}, {w[9]['mark_end']})")
        d = export(sim, img, "card-9")
        src, tr = find(d, "USR/REC_0001.RAW"), find(d, "USR/REC_0001_T.RAW")
        check(tr is not None and open(tr, "rb").read() == open(src, "rb").read()[st * 4:en * 4],
              "REC_0001_T.RAW is exactly the part between start and end")
        pk = find(d, "USR/REC_0001_T.PKS")
        check(pk is not None and read_pks(pk) == peaks_of_raw(tr), "with its peak file")
        jt = json.load(open(find(d, "USR/REC_0001_T.JSN")))
        j1 = json.load(open(find(d, "USR/REC_0001.JSN")))
        check(jt.get("trimmed_from") == "REC_0001" and jt.get("edit") == {"start": 0, "end": en - st,
              "slices": [x - st for x in added]} and jt.get("id") == "REC_0001_T",
              f"its JSN: trimmed_from, the markers ({jt.get('edit')})")
        check(j1.get("edit") == {"start": 0, "end": F, "slices": added}, f"REC_0001.JSN keeps its markers ({j1.get('edit')})")
        check(not [n for n in os.listdir(os.path.dirname(tr)) if n.upper().endswith(".TMP")], "no .TMP files left")
    else:
        check(False, f"ten waveform states ({len(s)})")

    # a recording of clicks: 2 kHz bursts of 40 ms every 0.25 s, silence between
    clicks = os.path.join(OUT, "input-clicks.wav")
    with open(clicks, "wb") as f:
        n = 44100
        f.write(b"RIFF" + struct.pack("<I", 36 + 4 * n) + b"WAVEfmt " +
                struct.pack("<IHHIIHH", 16, 1, 2, 44100, 44100 * 4, 4, 16) + b"data" + struct.pack("<I", 4 * n))
        out = []
        for i in range(n):
            k = (i - 4410) % 11025
            v = int(16000 * math.sin(2 * math.pi * 2000 * k / 44100) * math.exp(-k / 600)) if k < 1764 else 0
            out.append(struct.pack("<hh", v, v))
        f.write(b"".join(out))
    r = Run(sim, img, "9-auto", audio_in=clicks)
    r.do("wait:2500 idle")
    r.do("fwd:2 press idle press wait:1500 press wait:600")      # Rec: record 1.5 s of clicks
    r.do("bwd:1 press idle state")                              # Edit: the list on it
    r.do("press wait:500 idle")
    r.do("press fwd:9 press idle state")                        # Auto slices: more
    r.do("long idle long idle")
    r.finish()
    s = r.states()
    name = (s[0].get("browser") or {}).get("name") if s else None
    w = s[-1].get("wave") if s else None
    d = export(sim, img, "card-9b")
    raw = find(d, f"USR/{name}.RAW") if name else None
    if w and raw:
        L, _ = read_raw(raw)
        onsets = [i for i in range(1, len(L)) if abs(L[i]) > 0 and all(v == 0 for v in L[max(0, i - 2000):i])]
        sl = w["slices"]
        # (none is set in the first 1024 frames: a click there, or just after, may be left out)
        if onsets and onsets[0] < 1030 and (not sl or sl[0] > onsets[0]): onsets = onsets[1:]
        check(len(onsets) >= 4 and len(sl) == len(onsets) and all(0 <= b - a <= 2 for a, b in zip(sl, onsets)),
              f"auto slices: one at each click, on its first sample ({len(sl)} slices, {len(onsets)} clicks; {sl}; {onsets})")
    else:
        check(False, f"the clicks recording and its waveform ({name}, {w})")


@phase("10")
def slice_mode_phase(sim):
    print("== 10: Slice play mode: each trigger plays the next slice; a CV picks one (matrix V1 Slice)")
    img = card_image(sim, "10")
    # the input: 330, 550, 770, 990 Hz, each 0.2 s and 0.05 s of silence, in a loop
    steps = os.path.join(OUT, "input-steps.wav")
    tones = (330, 550, 770, 990)
    with open(steps, "wb") as f:
        n = 44100
        f.write(b"RIFF" + struct.pack("<I", 36 + 4 * n) + b"WAVEfmt " +
                struct.pack("<IHHIIHH", 16, 1, 2, 44100, 44100 * 4, 4, 16) + b"data" + struct.pack("<I", 4 * n))
        out = []
        for i in range(n):
            k, j = divmod(i, 11025)
            v = int(12000 * math.sin(2 * math.pi * tones[k] * j / 44100)) if j < 8820 else 0
            out.append(struct.pack("<hh", v, v))
        f.write(b"".join(out))
    # Play > Voice 1 > Source, its second row, Mode, one step back: Single -> Slice
    SLICE_MODE = "press idle press idle fwd:9 press idle fwd:2 press bwd:1 press idle long idle long idle long idle"
    r = Run(sim, img, "10-slice-mode", audio_in=steps)
    r.do("wait:2500 idle")
    r.do("fwd:2 press idle press wait:1500 press wait:600")      # Rec: 1.5 s of the steps
    res = r.do("bwd:1 press idle state")                         # Edit: the list on it
    name = ((res.states[-1].get("browser") or {}).get("name")) if res and res.states else None
    r.do("press wait:500 idle")
    r.do("press fwd:9 press idle state")                         # Auto slices: more
    marks = (r.states()[-1].get("wave") or {}) if r.states() else {}
    r.do("long idle long idle long idle")                        # back to main (on Rec)
    found, where = choose_for_slot(r, 1, "user", name or "?")
    res = r.do(SLICE_MODE + " state")
    st_mode = res.states[-1]["voices"][0] if res and res.states else None
    n_sl = len(marks.get("slices", [])) + 1
    played = []
    for _ in range(n_sl + 1):                                    # every slice, then the first again
        res = r.do("rec:350 gate:1=250 audio state")
        played.append((res.states[-1]["voices"][0]["slice"] if res and res.states else None))
    # the same page again: the waveform with the slices, the one played last lit
    def slices_view(cmd):
        """what the box shows: the columns of the markers by colour, and those lit"""
        res = r.do(cmd + " idle shot")
        if not res or not res.shots: return {}
        s = res.shots[-1][1]
        px = lambda x, y: tuple(s.rgb[((141 + y) * s.w + 10 + x) * 3:][:3])
        near = lambda p, q: all(abs(i - j) < 9 for i, j in zip(p, q))
        whole = lambda x, q: all(near(px(x, y), q) for y in range(76) if y % 4 != 3)
        return {"start": [x for x in range(301) if whole(x, (0, 255, 0))], "end": [x for x in range(301) if whole(x, (252, 0, 0))],
                "slices": [x for x in range(301) if whole(x, (0, 255, 255))], "lit": [x for x in range(301) if near(px(x, 0), (0, 72, 88))]}
    views = [slices_view(f"{cmd} shot:{OUT}/10-slices-{i}.png") for i, cmd in enumerate((
        "tab:play idle press idle fwd:9 press", "gate:1=250 wait:300", "gate:1=250 wait:300"))]
    view_state = (r.do("state").states or [{}])[-1]
    r.do("long idle long idle long idle")
    check(matrix_set(r, 3, "Voice 1", "V1 Slice", 100), "CV 3 set to V1 Slice")
    r.do("state")
    picked = []
    for k in (2, 0, n_sl - 1, 1):
        res = r.do(f"cv:3={int((k + 0.5) / n_sl * 4095)} rec:350 gate:1=250 audio state")
        picked.append((k, res.states[-1]["voices"][0]["slice"] if res and res.states else None))
    r.do("cv:3=off")
    r.finish()
    a = r.audio()
    check(name is not None and name.startswith("REC_") and found,
          f"the steps recorded and put in slot 1 ({name}; {where or 'each screen as expected'})")
    check(st_mode is not None and st_mode["mode"] == "slice" and st_mode["slices"] == n_sl,
          f"voice 0 in Slice mode with the recording's {n_sl} slices ({st_mode})")
    check(played == list(range(n_sl)) + [0], f"each trigger plays the next slice, then the first again ({played})")
    F = marks.get("frames") or 1
    cols = [marks.get("mark_start", 0) * 300 // F] + [x * 300 // F for x in marks.get("slices", [])] + [marks.get("mark_end", 0) * 300 // F]
    check(all(v.get("start") == cols[:1] and v.get("slices") == cols[1:-1] and v.get("end") == cols[-1:] for v in views),
          f"Voice > Source: the slices over the waveform, where Rec > Edit has them ({cols}; {[(v.get('start'), v.get('slices'), v.get('end')) for v in views]})")
    lit = lambda v, k: v.get("lit") and all(cols[k] < x < cols[k + 1] for x in v["lit"]) and len(v["lit"]) >= cols[k + 1] - cols[k] - 1
    check(view_state.get("menu_name") == "macro_osc" and lit(views[0], 0) and lit(views[1], 1) and lit(views[2], 2 % n_sl),
          f"and the slice played last is lit, trigger after trigger ({[(v.get('lit') or [None])[0::max(1, len(v.get('lit') or [1]) - 1)] for v in views]})")
    check([g for _, g in picked] == [k for k, _ in picked], f"a CV on V1 Slice picks the slice ({picked})")
    d = export(sim, img, "card-10")
    raw = find(d, f"USR/{name}.RAW") if name else None
    if raw and len(a) == n_sl + 1 + 4:
        L, _ = read_raw(raw)
        bounds = [marks.get("mark_start", 0)] + marks.get("slices", []) + [marks.get("mark_end", len(L))]

        def slice_hz(k):
            """the tone in slice k: zero crossings of its loud part (None: under 50 ms of sound)"""
            part = L[bounds[k]:bounds[k + 1]]
            loud = [i for i, v in enumerate(part) if abs(v) > 1000]
            # the longest stretch without a gap (a slice may hold the end of one tone too)
            runs, a = [], None
            for i, x in enumerate(loud):
                if a is None:
                    a = x
                elif x - loud[i - 1] > 200:
                    runs.append((a, loud[i - 1]))
                    a = x
            if a is not None:
                runs.append((a, loud[-1]))
            a, b = max(runs, key=lambda r: r[1] - r[0], default=(0, 0))
            if b - a < 2205:
                return None
            return zc_hz(part[a:b])
        got = [(k, slice_hz(k), pitch(a[i])) for i, k in enumerate(list(range(n_sl)) + [0] + [k for k, _ in picked])]
        bad = [g for g in got if g[1] is not None and not (abs(g[2] - g[1]) <= 0.06 * g[1])]
        check(not bad and sum(1 for g in got if g[1]) >= n_sl,
              f"each played slice sounds at its own pitch (slice, in the file, played: {got})")
    else:
        check(False, f"the recordings of the slices ({len(a)} of {n_sl + 5}) and the RAW ({raw})")


@phase("11")
def manage_phase(sim):
    print("== 11: managing recordings: delete (asks first), rename (a slot follows), WAV download")
    rec = input_frames(22050)
    img = card_image(sim, "11", {"REC_0001": (rec, None), "REC_0002": (rec, None), "STEPS": (rec, [5000, 11000, 16000])}, "STEPS")
    r = Run(sim, img, "11-manage")
    r.do("wait:2500 idle state")
    code, lst = web_json("GET", "/api/sounds")
    names = [x["name"] for x in lst.get("sounds", [])] if code == 200 else []
    code_w, wav = web("GET", "/api/sounds/wav?name=REC_0002")
    bad = [web("GET", "/api/sounds/wav?name=" + q)[0] for q in ("..%2FCONFIG", "CONFIG.JSN", "NOPE")]
    slots0 = (r.states()[-1] if r.states() else {})

    def home():
        for _ in range(6):
            st = r.do("state").states[-1]
            if st.get("menu_name") == "main":
                return
            r.do("long idle")

    def pick(name, nav):
        """main (on nav) -> Rec > Edit -> the waveform of name"""
        home()
        st = r.do(nav + " press idle bwd:1 press idle state").states[-1]
        for _ in range(20):
            if (st.get("browser") or {}).get("name") == name:
                break
            st = r.do("fwd:1 wait:300 state").states[-1]
        return r.do("press wait:500 idle state").states[-1]
    # delete REC_0002: the list (on Play) to "Delete the file" (15 on), No first, then Yes
    pick("REC_0002", "fwd:2")
    ask = r.do("press fwd:15 press idle state").states[-1]
    no = r.do("press idle state").states[-1]                      # No: back to the waveform
    r.do("press press idle state")                                 # the list opens on Delete again
    yes = r.do("fwd:1 idle state").states[-1]
    gone = r.do("press wait:1000 idle state").states[-1]
    # rename slot 1's sound: append "X"
    slot_name = ((slots0.get("slots") or [{}])[0]).get("name", "?")
    pick(slot_name, "")
    ren = r.do("press fwd:14 press idle state").states[-1]
    done = r.do("type:X key:save wait:800 idle state").states[-1]
    # delete is refused for a sound in a slot
    refused = r.do("press fwd:15 press idle state").states[-1]
    home()
    after = r.do("state").states[-1]
    # Voice > Sound > My sounds: a long press leaves without changing the voice's sound
    open_sounds(r, 1, "user")
    user = r.do("fwd:1 wait:300 state").states[-1]
    left = r.do("long idle state").states[-1]
    r.finish()
    check(code == 200 and "REC_0002" in names, f"/api/sounds lists the USR sounds ({len(names)}: {names[:4]}...)")
    check(names == sorted(names, key=str.lower) and len(set(names)) == len(names), "/api/sounds is sorted by name, each once")
    check(code_w == 200 and wav[:4] == b"RIFF" and wav[8:16] == b"WAVEfmt " and
          struct.unpack("<HII", wav[22:32]) == (2, 44100, 176400) and
          struct.unpack("<I", wav[40:44])[0] == len(wav) - 44 > 0,
          f"a sound downloads as a WAV file, 44.1 kHz stereo ({code_w}, {len(wav)} bytes)")
    check(bad == [400, 400, 404], f"the download serves USR sounds only (other names: {bad})")
    check((ask.get("wave") or {}).get("action") == "confirm_no" and (no.get("menu_name") == "wave") and
          (yes.get("wave") or {}).get("action") == "confirm_yes" and gone.get("menu_name") == "rec_files",
          f"Delete asks first (No, then Yes), then returns to the file list "
          f"({(ask.get('wave') or {}).get('action')}, {no.get('menu_name')}, {(yes.get('wave') or {}).get('action')}, "
          f"{gone.get('menu_name')})")
    check(ren.get("menu_name") == "rec_rename" and (done.get("wave") or {}).get("name") == slot_name + "X",
          f"Rename takes a new name ({slot_name} -> {(done.get('wave') or {}).get('name')})")
    check(((after.get("slots") or [{}])[0]) == {"name": slot_name + "X", "file": f"/USR/{slot_name}X.RAW"} and
          after.get("voices", [{}])[0].get("slices") == slots0.get("voices", [{}])[0].get("slices"),
          f"slot 1 follows the rename and keeps its slices ({(after.get('slots') or [None])[0]}, "
          f"{after.get('voices', [{}])[0]})")
    check((refused.get("wave") or {}).get("name") == slot_name + "X" and refused.get("menu_name") == "wave",
          "Delete is refused for a sound in a slot (it stays in the waveform view)")
    check(user.get("menu_name") == "slot_user" and left.get("menu_name") == "macro_osc" and
          left.get("slots") == after.get("slots"),
          f"a long press leaves My sounds, the slot unchanged ({user.get('menu_name')} -> {left.get('menu_name')})")
    d = export(sim, img, "card-11")
    usr = find(d, "USR") or os.path.join(d, "USR")
    files = {f.upper() for f in os.listdir(usr)} if os.path.isdir(usr) else set()
    check(not any(f.startswith("REC_0002.") for f in files), f"REC_0002's RAW, JSN and PKS are gone")
    check({f"{slot_name}X.RAW".upper(), f"{slot_name}X.JSN".upper()} <= files and
          not any(f.startswith(slot_name.upper() + ".") for f in files),
          f"the renamed sound's files carry the new name")
    jp = find(d, f"USR/{slot_name}X.JSN")
    j = json.load(open(jp)) if jp else {}
    check(j.get("id") == slot_name + "X" and (j.get("edit") or {}).get("slices"),
          f"its JSN has the new id and keeps its markers (id {j.get('id')}, {len((j.get('edit') or {}).get('slices', []))} slices)")


@phase("12")
def buttons_phase(sim):
    print("== 12: the buttons: a short press opens or selects, a long press steps back one level")
    img = card_image(sim, "12")
    r = Run(sim, img, "12-buttons")
    r.do("wait:2500 idle")
    # Voice > Sound opens the list of the kind the voice has now
    slot1 = (r.do("state").states[-1].get("slots") or [{}])[0].get("file", "")
    sounds_list = "slot_filebrowser" if slot1.upper().startswith("/RAW/") else "slot_user"
    steps = [                       # (buttons, the menu expected after them)
        ("long idle", "live"),                          # the top: held, the Live page
        ("long idle", "main"),
        ("press idle", "play"),                         # a short press opens the tab
        ("press idle", "voice"),
        ("bwd:1 press idle", "distortion"),             # (the last row)
        ("press idle", "distortion"),                   # Type selected for turning
        ("long idle", "distortion"),                    # released, still on the page
        ("long idle", "voice"),
        ("bwd:3 press idle", "macro_osc"),              # Source
        ("fwd:2 press idle", "macro_osc"),              # a sample's Mode selected
        ("long idle", "macro_osc"),
        ("long idle", "voice"),
        ("long idle", "play"),
        ("bwd:1 press idle", "cv_matrix"),
        ("press idle", "cv_matrix"),                    # CV 1: set in Voice, not selected
        ("fwd:2 press fwd:1 press idle", "cv_matrix"),  # CV 3, its amount selected
        ("long idle", "cv_matrix"),                     # the amount released
        ("long idle", "cv_matrix"),                     # the row released
        ("long idle", "play"),
        ("long idle", "main"),
        ("press idle press idle", "voice"),
        ("fwd:9 press idle", "macro_osc"),
        ("fwd:1 press idle", "slot_typeselect"),        # Sound
        ("press wait:800", sounds_list),
        ("long idle", "macro_osc"),                     # back, nothing chosen
        ("long idle", "voice"),
        ("long idle", "play"),
        ("long idle", "main"),
        ("fwd:5 press idle", "more"),                   # Play + 5 = More
        ("press idle", "settings"),
        ("press idle", "settings_wifi"),                # the SSID: the networks found
        ("press idle", "settings_input"),               # "Type the name"
        ("fwd:5 press idle", "settings_input"),         # typed a character
        ("long idle", "settings"),                      # cancelled
        ("long idle", "more"),
        ("long idle", "main"),
        ("tab:rec idle", "record"),                     # the harness's tab: from anywhere
        ("press wait:500 press idle tab:more idle", "more"),    # (recorded and stopped: while it records the page is never still)
        ("tab:play idle", "play"),
        ("tab:main idle", "main"),
    ]
    got = []
    for keys, want in steps:
        res = r.do(keys + " state")
        got.append((keys, want, (res.states[-1].get("menu_name") if res and res.states else None)))
    slots_after = r.do("state").states[-1].get("slots")
    r.finish()
    wrong = [g for g in got if g[1] != g[2]]
    check(not wrong, f"each press goes where the rule says ({len(got)} steps; wrong: {wrong})")
    with open(find(export(sim, img, "card-12"), "CONFIG.JSN")) as f:
        cfg = json.load(f)
    with open(os.path.join(HERE, "ci-card", "CONFIG.JSN")) as f:
        ssid_before = json.load(f).get("settings", {}).get("ssid")
    check(cfg.get("settings", {}).get("ssid") == ssid_before, "a cancelled input leaves the setting as it was")
    check(slots_after == [{k: v for k, v in sl.items() if k in ("name", "file")} for sl in cfg.get("slots", [])],
          "leaving the sounds list with a long press leaves the slot unchanged")


@phase("13")
def monitor_phase(sim):
    print("== 13: Rec > Monitor: the input in the output while the Rec screen is open (Source Input)")
    img = card_image(sim, "13")
    tone = input_tone()
    rms = AMP / math.sqrt(2)
    r = Run(sim, img, "13-monitor", audio_in=tone)
    r.do("wait:2500 idle")
    r.do("fwd:2 press idle")                                     # main -> Rec (on Record)
    r.do("rec:500 audio state")                                  # Monitor off
    r.do("bwd:2 press fwd:1 press idle")                         # Monitor (2nd last row) on
    r.do("rec:500 audio state")
    r.do("bwd:6 press fwd:1 press idle")                         # Source: Input -> Output
    r.do("rec:500 audio state")
    r.do("press bwd:1 press idle")                               # Source back to Input
    r.do("rec:500 audio state")
    r.do("long idle")                                            # leave the Rec screen
    r.do("rec:500 audio state")
    r.do("press idle")                                           # back in: the setting kept
    r.do("rec:500 audio state")
    r.do("bwd:2 press fwd:1 press idle long idle")               # Monitor off again
    # the harness's raw input measurement and codec writes (the module session's tools)
    rin = r.do("inlevel:300 codec:0217")
    # an upload with slice markers (the web page sends a WAV's cue points): kept in order
    # and in range (50 comes too late, 999999 is past the end, 200 too late)
    sliced = struct.pack("<hh", 3000, -3000) * 44100
    code_s, _ = web("PUT", "/drop_sample", sliced, {"Name": "ci_sliced", "Slices": "100,50,30000,999999,200"})
    code_n, _ = web("PUT", "/drop_sample", sliced[:400], {"Name": "ci_plain"})
    # downloads carry the markers back as cue points
    code_ws, wav_s = web("GET", "/api/sounds/wav?name=ci_sliced")
    code_wp, wav_p = web("GET", "/api/sounds/wav?name=ci_plain")
    r.finish()
    a = r.audio()
    mon = [x.get("recorder", {}).get("monitor") for x in r.states() if "recorder" in x]
    check(len(a) == 6 and len(mon) == 6, f"six recordings ({len(a)}) and states ({len(mon)})")
    if len(a) == 6:
        lv = [level(x) for x in a]
        silent = lambda v: v[0] == 0 and v[1] == 0
        tone_ok = lambda v: near(v[0], rms) and near(v[1], rms) and near_hz(v[2], 440) and near_hz(v[3], 1000)
        check(silent(lv[0]) and mon[0] is False, f"Monitor off: silence ({lv[0][:2]})")
        check(tone_ok(lv[1]) and mon[1] is True,
              f"Monitor on: the input at unity, 440 Hz left, 1000 Hz right ({lv[1]})")
        check(silent(lv[2]) and mon[2] is False, f"Source Output: no monitoring ({lv[2][:2]})")
        check(tone_ok(lv[3]) and mon[3] is True, f"Source Input again: monitoring ({lv[3]})")
        check(silent(lv[4]) and mon[4] is False, f"the Rec screen left: no monitoring ({lv[4][:2]})")
        check(tone_ok(lv[5]) and mon[5] is True, f"the setting is kept: on again in the Rec screen ({lv[5]})")
    inl = {m[0]: m[1:] for m in (re.match(r"inlevel ([LR]) n=(\d+) peak=(\S+) rms=(\S+)", x).groups()
                                 for x in (rin.replies if rin else []) if x.startswith("inlevel "))}
    want_db = 20 * math.log10(rms / 32768)
    check(set(inl) == {"L", "R"} and all(abs(float(v[2]) - want_db) < 0.5 and int(v[0]) > 10000 for v in inl.values())
          and any(x == "codec 0217 sent" for x in rin.replies),
          f"inlevel measures both input channels at the tone's level ({want_db:.1f} dBFS: {inl}); codec: answers")
    # the module session's I2S test: a tone per output channel, the outputs patched into
    # the inputs (--loopback), measured by inlevel; the format bits read back as set
    r = Run(sim, img, "13-loopback", loopback=True)
    r.do("wait:2500 idle")
    rl = r.do("i2s tone:440/1000 inlevel:500 i2s:010110 i2s tone:off inlevel:300 i2s:111100")
    r.finish()
    reps = rl.replies if rl else []
    lvl = [dict(re.findall(r"(\w+)=(\S+)", x)) for x in reps if x.startswith("inlevel ")]
    bits = [x.split(" ", 1)[1] for x in reps if x.startswith("i2s ")]
    check(len(lvl) == 4 and abs(float(lvl[0]["hz"]) - 440) <= 5 and abs(float(lvl[1]["hz"]) - 1000) <= 5
          and all(abs(float(x["crest"]) - 3.0) <= 0.2 and abs(float(x["peak"]) + 24) <= 0.5 for x in lvl[:2])
          and all(x["zeros"] == x["n"] for x in lvl[2:]),
          f"tone: 440 Hz left, 1000 Hz right at -24 dBFS, clean, through the loopback; off: silence ({lvl})")
    check(bits[:2] == ["rx_msb_right=1 rx_msb_shift=1 tx_msb_right=1 tx_msb_shift=1 rx_right_first=0 tx_right_first=0",
                       "rx_msb_right=0 rx_msb_shift=1 tx_msb_right=0 tx_msb_shift=1 rx_right_first=1 tx_right_first=0"],
          f"i2s: the format bits start as ESP-IDF v5.5 sets them and read back as set ({bits[:2]})")
    d = export(sim, img, "card-13")
    js = find(d, "USR/ci_sliced.JSN")
    edit = (json.load(open(js)).get("edit") if js else None)
    check(code_s == 200 and edit == {"start": 0, "end": 44100, "slices": [100, 30000]},
          f"an upload's Slices header becomes its markers, ordered and in range ({code_s}, {edit})")
    jp = find(d, "USR/ci_plain.JSN")
    check(code_n == 200 and jp is not None and "edit" not in json.load(open(jp)),
          "an upload without Slices has no markers")

    def wav_chunks(b):
        """{chunk id: bytes} of a WAV file, and whether the RIFF size matches"""
        out, p = {}, 12
        while p + 8 <= len(b):
            cid, ln = b[p:p + 4], struct.unpack("<I", b[p + 4:p + 8])[0]
            out[cid] = b[p + 8:p + 8 + ln]
            p += 8 + ln + (ln & 1)
        return out, len(b) >= 12 and struct.unpack("<I", b[4:8])[0] == len(b) - 8 and p == len(b)
    ch_s, ok_s = wav_chunks(wav_s)
    ch_p, ok_p = wav_chunks(wav_p)
    cue = ch_s.get(b"cue ", b"")
    pts = [struct.unpack("<II4sIII", cue[4 + 24 * i:28 + 24 * i]) for i in range(struct.unpack("<I", cue[:4])[0])] if cue else []
    check(code_ws == 200 and ok_s and [(x[1], x[2], x[5]) for x in pts] == [(100, b"data", 100), (30000, b"data", 30000)]
          and ch_s.get(b"data") == sliced,
          f"a download carries the markers as cue points ({[(x[1], x[5]) for x in pts]}), the audio intact")
    check(code_wp == 200 and ok_p and b"cue " not in ch_p and ch_p.get(b"data") == sliced[:400],
          "a sound without markers downloads without a cue chunk")


@phase("14")
def kit_phase(sim):
    print("== 14: kits: sounds joined into one file, a slice each (one with start and end markers)")
    img = card_image(sim, "14")
    parts = {"kit_a": tone_raw(330, 0.3), "kit_b": tone_raw(550, 0.5), "kit_c": tone_raw(770, 0.3)}
    # kit_b's start and end markers: 0.1-0.4 s (the kit takes that part)
    jsn_b = os.path.join(OUT, "kit_b.JSN")
    with open(jsn_b, "w") as f:
        json.dump({"name": "kit_b.raw", "id": "kit_b", "description": "", "tags_s": "", "username": "myself",
                   "url": "local", "license": "own license",
                   "edit": {"start": 4410, "end": 17640, "slices": []}}, f)
    r = Run(sim, img, "14-kit")
    r.do("wait:2500 idle")
    codes = [web("PUT", "/drop_sample", d, {"Name": n})[0] for n, d in parts.items()]
    r.do(f"put:/USR/kit_b.JSN={jsn_b}")
    ok_nav = browse_to(r, "tab:rec bwd:1 press idle", "+ Make a kit")
    r.do("press idle")
    added = []
    for n in parts:
        added.append(browse_to(r, "idle", n))
        r.do("press idle")
    ok_make = browse_to(r, "idle", "= Make the kit (3 sounds)")
    res = r.do("press wait:2000 idle state")
    w = (res.states[-1].get("wave") or {}) if res and res.states else {}
    kit = w.get("name") or "?"
    found, where = choose_for_slot(r, 1, "user", kit)
    r.do("tab:play idle press idle fwd:9 press idle fwd:2 press bwd:1 press idle long idle long idle long idle")   # Source > Mode: Slice
    matrix_set(r, 3, "Voice 1", "V1 Slice", 100)
    picked = []
    for k in (2, 0, 1):
        res = r.do(f"cv:3={int((k + 0.5) / 3 * 4095)} rec:350 gate:1=250 audio state")
        picked.append(res.states[-1]["voices"][0]["slice"] if res and res.states else None)
    r.do("cv:3=off")
    r.finish()
    a = r.audio()
    check(codes == [200, 200, 200] and ok_nav and all(added) and ok_make,
          f"the kit screen: three sounds added, made ({codes}, {ok_nav}, {added}, {ok_make})")
    check(kit.startswith("KIT_") and w.get("slices") == [13230, 26460] and w.get("mark_end") == 39690,
          f"{kit} opens with a slice at each joint ({w.get('slices')}, end {w.get('mark_end')})")
    d = export(sim, img, "card-14")
    kraw = find(d, f"USR/{kit}.RAW")
    want = parts["kit_a"] + parts["kit_b"][4410 * 4:17640 * 4] + parts["kit_c"]
    check(kraw is not None and open(kraw, "rb").read() == want,
          "the kit is the sounds joined, kit_b from its start to its end marker, byte for byte")
    kj = find(d, f"USR/{kit}.JSN")
    kjs = json.load(open(kj)) if kj else {}
    check(kjs.get("kit_of") == "kit_a, kit_b, kit_c" and kjs.get("description", "").startswith("Kit of 3 sounds"),
          f"its information lists the sounds in order ({kjs.get('kit_of')})")
    check(found and picked == [2, 0, 1], f"in slot 1 in Slice mode, a CV picks each sound ({where or 'chosen'}, {picked})")
    if len(a) == 3:
        hz = [pitch(x) for x in a]
        want_hz = [770, 330, 550]
        check(all(abs(h - w_) <= 0.06 * w_ for h, w_ in zip(hz, want_hz)),
              f"each plays its own sound ({hz}; {want_hz} expected)")
    else:
        check(False, f"three recordings ({len(a)})")


@phase("15")
def voct_phase(sim):
    print("== 15: V/oct: Pitch CV and More > Calibrate CV on a module whose CV 1 reads 2 % high with 0 V shifted")
    img = card_image(sim, "15")
    Z1, K1 = 850, 600           # this module's CV 1: 0 V reads 850, 600 counts/V (the default: 836, 588)
    r = Run(sim, img, "15-voct")
    r.do("wait:2500 idle")
    code = web("PUT", "/drop_sample", tone_raw(220, 20, 10000), {"Name": "voct_tone"})[0]
    found, where = choose_for_slot(r, 1, "user", "voct_tone")
    res = r.do("tab:play idle press idle fwd:3 press fwd:2 press idle long idle long idle long idle "   # Pitch CV: V/oct
               f"cv:1={Z1 + 2 * K1} wait:100 state")
    v0 = (res.states[-1]["voices"][0] if res and res.states else {})
    # the play screen's waveform of the new sound: worked out in the background (its peak
    # file made from the RAW), the task looks once a second
    res = r.do("tab:play idle wait:2500 state")
    waves = [v.get("wave") for v in (res.states[-1]["voices"] if res and res.states else [])]

    def freq_at(v):
        res = r.do(f"cv:1={round(Z1 + K1 * v)} wait:200 rec:1500 freq")
        f = [x for x in (res.replies if res else []) if x.startswith("freq ")]
        return float(f[0].split()[1][2:]) if f else 0.0

    def cents(a, b):
        return 1200 * math.log2(a / b) if a > 0 and b > 0 else 9999.0

    r.do("gate:1=on wait:100")
    before = {v: freq_at(v) for v in (1, 2)}     # +2 V is the root (uncalibrated, higher reads higher)
    r.do("gate:1=off wait:300")
    m = "press wait:900 idle"
    res = r.do(f"tab:more fwd:1 press idle press idle cv:1={Z1} cv:2=836 cv:3=2048 cv:4=2048 {m} "
               f"cv:1={Z1 + K1} {m} cv:1={Z1 + 3 * K1} {m} press idle fwd:1 press idle press idle state")
    cal = (res.states[-1].get("cvcal") or {}) if res and res.states else {}
    r.do("press idle gate:1=on wait:100")
    after = {v: freq_at(v) for v in (0, 1, 2, 3)}
    # 8 s at the sample's own pitch: no jump (a stale buffer switch request used to skip the
    # rest of an 8 KB buffer, about one jump in 2-5 s here)
    res = r.do(f"cv:1={Z1 + 2 * K1} wait:200 rec:8000 freq")
    fq = [x for x in (res.replies if res else []) if x.startswith("freq ")]
    jumps = re.search(r"glitches=(\d+)/(\d+)", fq[0]) if fq else None
    # above the sample's own pitch: 1.5 times (+2.585 V), and past the top (+5 V: held at
    # two octaves up, PB_MAX_OCTAVES); 3 s at twice the speed without a jump. The tone from
    # its start again: 15 s of its 20 are used up by now
    r.do("gate:1=off wait:100 gate:1=on wait:100")
    up15, top, over = freq_at(2 + math.log2(1.5)), freq_at(4), freq_at(5)
    r.do("gate:1=off wait:100 gate:1=on wait:100")      # 16 s of the tone used at 4 times
    res = r.do(f"cv:1={Z1 + 3 * K1} wait:200 rec:3000 freq")
    fq2 = [x for x in (res.replies if res else []) if x.startswith("freq ")]
    jumps2 = re.search(r"glitches=(\d+)/(\d+)", fq2[0]) if fq2 else None
    res = r.do("blocktime:500")
    bt = [x for x in (res.replies if res else []) if x.startswith("blocktime ")]
    bt_n = re.search(r"n=(\d+)", bt[0]) if bt else None
    r.do("gate:1=off cv:1=off cv:2=off cv:3=off cv:4=off")
    # a RAW without its JSN (copied onto the card by hand) in the User browser: it used to
    # crash the browser (a missing description read as a string)
    bare = os.path.join(OUT, "bare.RAW")
    with open(bare, "wb") as f:
        f.write(tone_raw(440, 0.2))
    r.do(f"put:/USR/no_jsn.RAW={bare}")
    shown = browse_sounds(r, 1, "user", "no_jsn")
    alive = bool(r.do("fwd:1 wait:300 long idle long idle state").states)
    r.do("rm:/USR/no_jsn.RAW")
    # anti-aliasing (PB_ANTIALIAS): a 15 kHz tone at twice its speed would be 30 kHz and
    # folds back to 14.1 kHz; averaging each step's two samples takes 6.3 dB off it
    code_hi = web("PUT", "/drop_sample", tone_raw(15000, 8), {"Name": "aa_tone"})[0]
    hi_ok = browse_sounds(r, 1, "user", "aa_tone")
    if hi_ok:
        r.do("press wait:300")
        hi_ok = wait_menu(r, "macro_osc", 30)
        r.do(LEAVE)

    def level_at(v):
        """the output's median RMS (16 bit) and zero crossings per second over 1 s, from a
        trigger: the phase between samples starts at 0 and stays there at an exact speed
        (Semitones: 1 and 2 exactly). In V/oct the speed is only nearly exact, the phase
        drifts, and the interpolation dulls 15 kHz by up to 6 dB depending on where it is."""
        res = r.do(f"gate:1=off wait:100 cv:1={round(Z1 + K1 * v)} wait:400 gate:1=on wait:1500 rec:1000 audio")
        rows = [a[2] for a in res.audio][0] if res and res.audio else []
        if not rows:
            return 0, 0
        return sorted(x[1] for x in rows)[len(rows) // 2], sorted(x[4] for x in rows)[len(rows) // 2]

    # Voice 1's Pitch CV one step back, from V/oct to Semitones
    r.do("tab:play idle press idle fwd:3 press bwd:1 press idle long idle long idle long idle")
    hi1, hi2 = level_at(2), level_at(3)
    r.do("gate:1=off cv:1=off")
    r.finish()
    check(jumps is not None and jumps.group(1) == "0" and jumps.group(2) == "0",
          f"8 s of the tone with no jump in the playback ({fq[0] if fq else 'no freq reply'})")
    check(up15 > 0 and abs(cents(up15, 330)) < 1 and abs(cents(top, 880)) < 1 and abs(cents(over, 880)) < 1,
          f"above the sample's pitch: 1.5 times plays 330 Hz ({up15:.3f}), +4 V two octaves up ({top:.3f}), "
          f"+5 V is held there "
          f"({over:.3f} Hz, 880 expected)")
    check(jumps2 is not None and jumps2.group(1) == "0" and jumps2.group(2) == "0",
          f"3 s at twice the speed with no jump ({fq2[0] if fq2 else 'no freq reply'})")
    check(bt_n is not None and int(bt_n.group(1)) > 500,
          f"blocktime times the audio task's blocks ({bt[0] if bt else 'no reply'})")
    db_hi = 20 * math.log10(hi2[0] / hi1[0]) if hi1[0] and hi2[0] else 0.0
    check(code_hi == 200 and hi_ok and hi1[0] > 0 and abs(hi2[1] - 14100) < 300 and db_hi < -5,
          f"anti-aliasing: 15 kHz at twice the speed folds to {hi2[1]} crossings/s at {db_hi:+.1f} dB "
          f"(-6.3 expected; without the filter about 0)")
    check(shown and alive, f"a USR RAW without its JSN shows in the User browser, which goes on past it ({shown}, {alive})")
    check(code == 200 and found and v0.get("speed") is not None,
          f"a 220 Hz tone in slot 1, Voice 1's Pitch CV on V/oct ({code}, {where or 'chosen'}, speed {v0.get('speed')})")
    check(waves[:1] == [True], f"the play screen shows voct_tone's waveform (voices' waveforms {waves})")
    check(15 < cents(before[2], before[1]) - 1200 < 35,
          f"uncalibrated, this module's octave is about 24 cents too wide ({cents(before[2], before[1]) - 1200:+.1f} cents)")
    check(cal.get("message") == "Saved" and cal.get("zero") == [Z1, 836, 2048, 2048]
          and cal.get("counts_per_volt") == [K1, 588, 410, 410],
          f"More > Calibrate CV: 0 V, C1, C3 on CV 1, CV 2 skipped, saved ({cal})")
    check(abs(cents(after[2], 220)) < 1, f"calibrated: +2 V plays the tone as recorded ({after[2]:.3f} Hz)")
    octs = [cents(after[v + 1], after[v]) - 1200 for v in (0, 1, 2)]
    check(all(abs(c) < 1 for c in octs),
          f"calibrated: each volt an octave to a cent (0/1/2/3 V: {', '.join(f'{c:+.2f}' for c in octs)} cents)")


@phase("16")
def no_wifi_phase(sim):
    print("== 16: without WiFi, the Sample tab says so and goes back")
    img = card_image(sim, "16")
    r = Run(sim, img, "16-nowifi", no_wifi=True)
    r.do("wait:3000 idle")
    shown = r.do("tab:sample wait:300 state")
    later = r.do("wait:3200 state")
    pressed = r.do("tab:sample wait:300 press wait:300 state")
    r.finish()
    menus = [(x.states[-1].get("menu_name") if x and x.states else None) for x in (shown, later, pressed)]
    check(menus == ["browse", "main", "main"],
          f"Sample without WiFi: its message, then the main menu after 2.5 s or at a press ({menus})")


@phase("17")
def read_error_phase(sim):
    print("== 17: a card read error: the voice reopens its file and plays on")
    img = card_image(sim, "17")
    r = Run(sim, img, "17-readfail")
    r.do("wait:2500 idle")
    code_rf = web("PUT", "/drop_sample", tone_raw(110, 12), {"Name": "rf_tone"})[0]
    found_rf, _ = choose_for_slot(r, 1, "user", "rf_tone")
    r.do("gate:1=on wait:1000")
    r.do("readfail:1 wait:150 readfail:1 wait:150 readfail:1")
    res = r.do("rec:1500 freq state")
    r.do("gate:1=off")
    r.finish()
    fq = [x for x in res.replies if x.startswith("freq ")] if res else []
    rd = res.states[-1]["voices"][0].get("reader", {}) if res and res.states else {}
    gl = re.search(r"glitches=(\d+)/(\d+)", fq[0]) if fq else None
    check(code_rf == 200 and found_rf and rd.get("read_errors") == 3 and rd.get("reopens") == 3
          and rd.get("last_fr") == 0 and gl is not None and gl.group(1) == "0",
          f"three card read errors: reopened each time, the tone plays on ({rd.get('read_errors')} errors, "
          f"{rd.get('reopens')} reopens, last result {rd.get('last_fr')}; {fq[0].split(' from_ms')[0] if fq else 'no freq'})")


@phase("18")
def width_cv_phase(sim):
    print("== 18: voice 2's filter width follows its own matrix destination (V2 Flt Width)")
    img = card_image(sim, "18")
    r = Run(sim, img, "18-v1-width")
    r.do("wait:2500 idle")
    code_fw = web("PUT", "/drop_sample", tone_raw(2000, 12), {"Name": "fw_tone"})[0]
    found_fw, _ = choose_for_slot(r, 2, "user", "fw_tone")
    # voice 2: Filter Active on, Band-pass, Width 0.1 octave (around 1 kHz: the 2 kHz tone is
    # cut); CV 3: V2 Flt Width, 100 %
    r.do("tab:play idle fwd:1 press idle fwd:10 press idle press fwd:1 press idle fwd:1 press fwd:2 press idle "
         "fwd:3 press bwd:9 press idle long idle long idle long idle")
    matrix_set(r, 3, "Voice 2", "V2 Flt Width", 100)
    r.do("gate:2=on wait:500")
    lv = []
    for v in (0, 2048):
        res = r.do(f"cv:3={v} wait:300 rec:500 audio")
        rows = [a[2] for a in res.audio][0] if res and res.audio else []
        lv.append(sorted(x[1] for x in rows)[len(rows) // 2] if rows else 0)
    r.do("gate:2=off cv:3=off")
    r.finish()
    check(code_fw == 200 and found_fw and lv[0] > 0 and lv[1] > 2 * lv[0],
          f"CV 3 on V2 Flt Width changes voice 2's filtered level ({lv[0]} -> {lv[1]}; it followed V1 Flt Width "
          f"before, so stayed the same)")

    # Settings > Swap CV 6/7 (Antumbra's version): off, CV 6 sets voice 1's volume; on, CV 7
    # does, at once and after a restart
    r = Run(sim, img, "18-swap-cv")
    r.do("wait:2500 idle")
    choose_for_slot(r, 1, "user", "fw_tone")

    def volume_from():
        """which of the two inputs opens voice 1's volume, routed from CV 6"""
        lv = []
        for c in ("cv:6=4095 cv:7=0", "cv:6=0 cv:7=4095"):
            res = r.do(f"tab:main {c} gate:1=on wait:400 rec:300 audio gate:1=off wait:200")
            rows = res.audio[0][2] if res and res.audio else []
            lv.append(sorted(x[1] for x in rows)[len(rows) // 2] if rows else 0)
        return "CV 6" if lv[0] > 4 * lv[1] else "CV 7" if lv[1] > 4 * lv[0] else str(lv)

    def turn_swap():
        res = r.do("tab:more idle state")
        for _ in range(6):
            res = r.do("press idle state")
            if res and res.states and res.states[-1].get("menu_name") == "settings":
                break
            r.do("long idle fwd:1")
        r.do("fwd:7 press fwd:1 press long idle long idle")
    matrix_set(r, 6, "Voice 1", "V1 Volume", 100)
    swapped = [volume_from()]
    turn_swap()
    swapped.append(volume_from())
    r.finish()
    r = Run(sim, img, "18-swap-cv-2")
    r.do("wait:2500 idle")
    matrix_set(r, 6, "Voice 1", "V1 Volume", 100)
    swapped.append(volume_from())
    turn_swap()
    swapped.append(volume_from())
    r.do("cv:6=off cv:7=off")
    r.finish()
    stored = json.load(open(find(export(sim, img, "card-18"), "CONFIG.JSN")))["settings"].get("swap_cv67")
    check(swapped == ["CV 6", "CV 7", "CV 7", "CV 6"] and stored is False,
          f"Settings > Swap CV 6/7: off, on, on after a restart, off again ({swapped}, stored {stored})")


@phase("19")
def macro_osc_phase(sim):
    print("== 19: Macro Osc: a voice plays a Plaits model instead of its sample")
    img = card_image(sim, "19")
    r = Run(sim, img, "19-macro-osc")
    r.do("wait:2500 idle")
    code_mo = web("PUT", "/drop_sample", tone_raw(440, 20), {"Name": "mo_tone"})[0]
    found_mo, _ = choose_for_slot(r, 1, "user", "mo_tone")
    # each menu visit releases the gate first: a sounding Macro Osc voice redraws its live
    # waveform on the play screen, so "idle" (the screen still for 300 ms) waits till it stops
    REL = "gate:1=off"
    MO = REL + " tab:play idle press idle fwd:9 press idle"   # Voice 1 > Source
    BACK = "long idle long idle long idle"
    VOCT = REL + " tab:play idle press idle fwd:3 press fwd:2 press idle " + BACK     # Pitch CV: V/oct
    PCV_OFF = REL + " tab:play idle press idle fwd:3 press bwd:2 press idle " + BACK

    def mo_freq(cmd):
        res = r.do(cmd + " rec:1000 freq")
        f = [x for x in (res.replies if res else []) if x.startswith("freq ")]
        return float(f[0].split()[1][2:]) if f else 0.0

    def cents(a, b):
        return 1200 * math.log2(a / b) if a > 0 and b > 0 else 9999.0

    def engine():
        res = r.do("state")
        st = res.states[-1] if res and res.states else {}
        return (st.get("voices") or [{}])[0].get("engine")

    def voct(cv):
        """(measured Hz, the Hz the sampler's speed at this CV gives C4): the Macro Osc
        follows Pitch CV as a sample does (speed 1 = C4)"""
        res = r.do(f"cv:1={cv} {STRIKE} state")
        sp = ((res.states[-1].get("voices") or [{}])[0].get("speed", 0.0)) if res and res.states else 0.0
        return mo_freq(""), 261.63 * sp

    r.do(f"{MO} press fwd:1 press {BACK}")                  # Source: Macro Osc
    eng_mo = engine()
    res = r.do(f"idle state shot:{OUT}/19-play-screen.png")     # the main menu (BACK ends there)
    panel_mo = (res.states[-1].get("voices") or [{}])[0].get("panel_macro") if res and res.states else None
    # (its low-pass gate, on: each strike pings it and it dies away, gate held or not)
    STRIKE = "gate:1=off wait:100 gate:1=on wait:200"
    c4 = mo_freq(STRIKE)                                    # Virtual Analog, Pitch 0 st: C4

    def lr(cmd):
        """the median RMS of the left and right channels, and how far apart the samples are"""
        res = r.do(cmd + f" {STRIKE} rec:500 audio")
        rows = [a[2] for a in res.audio][0] if res and res.audio else []
        med = lambda xs: sorted(xs)[len(xs) // 2] if xs else 0
        return med([x[1] for x in rows]), med([x[2] for x in rows])

    mono_l, mono_r = lr("")                                 # Aux OFF: the same on both sides
    aux_l, aux_r = lr(f"{MO} fwd:8 press fwd:1 press {BACK}")   # Aux: Right
    r.do(f"{MO} fwd:8 press bwd:1 press {BACK}")            # Aux OFF again
    # a voice never stops: the Macro Osc plays on after a setting changes (no overload
    # pause any more); the load monitor's counts are in the state
    res = r.do(f"{MO} fwd:2 press fwd:1 bwd:1 press {BACK} {STRIKE} rec:300 audio state")
    rows = [a[2] for a in res.audio][0] if res and res.audio else []
    st = res.states[-1] if res and res.states else {}
    load = (st.get("over_blocks"), st.get("late_blocks"), max((x[1] for x in rows), default=-1))
    r.do("gate:1=off")
    r.do(VOCT)
    # about +2 V and +3 V (the simulator's CV 1 is not the default calibration's exactly)
    f2, e2 = voct(2012)
    f3, e3 = voct(2600)
    r.do("cv:1=off " + PCV_OFF)
    # the first, a middle and the last model: a strike (the gate off and on again), its loudest moment
    # (that all of them sound: ctest macro-osc-sound)
    peaks = []
    for m in (0, 11, 23):
        r.do(f"{MO} fwd:1 press bwd:30 fwd:{m} press {BACK}")
        res = r.do("gate:1=off wait:100 gate:1=on wait:50 rec:600 audio")
        rows = [a[2] for a in res.audio][0] if res and res.audio else []
        peaks.append(max((x[3] for x in rows), default=0))
    r.do(f"gate:1=off {MO} press bwd:1 press {BACK}")       # Source: Sample again (the gate off:
                                                            # a playing sample moves the screen)
    eng_back = engine()
    res = r.do("idle state")
    panel_back = (res.states[-1].get("voices") or [{}])[0].get("panel_macro") if res and res.states else None
    tone = mo_freq("gate:1=off wait:100 gate:1=on wait:200")
    r.do("gate:1=off")
    r.finish()
    check(eng_mo == "Macro Osc" and abs(cents(c4, 261.63)) < 5,
          f"Source Macro Osc: the voice plays Virtual Analog at C4 ({eng_mo}, {c4:.2f} Hz, 261.63 expected)")
    check(mono_l > 500 and mono_l == mono_r and aux_l > 500 and aux_r > 500 and aux_r != aux_l,
          f"Macro Osc Aux: OFF the same on both channels ({mono_l}, {mono_r}), Right its AUX on the "
          f"right ({aux_l}, {aux_r})")
    check(isinstance(load[0], int) and isinstance(load[1], int) and load[2] > 500,
          f"the Macro Osc plays on after a setting changes (level {load[2]}); the load monitor "
          f"in the state (over_blocks {load[0]}, late_blocks {load[1]})")
    check(abs(cents(f2, e2)) < 10 and abs(cents(f3, e3)) < 10 and abs(cents(f3, 2 * f2)) < 40,
          f"Macro Osc with Pitch CV V/oct: the pitch a sample would play at the same CV, about +2 V and "
          f"+3 V an octave apart ({f2:.2f} Hz for {e2:.2f}, {f3:.2f} Hz for {e3:.2f})")
    check(min(peaks) >= 100, f"Macro Osc: a model chosen in the menu sounds when struck (the first, Granular, the last: peaks {peaks})")
    check(panel_mo == "Virtual Analog" and panel_back == "",
          f"the play screen: a Macro Osc slot's panel shows its model ({panel_mo!r}), a sample slot "
          f"its waveform again ({panel_back!r})")
    check(code_mo == 200 and found_mo and eng_back == "Sampler" and abs(cents(tone, 440.0)) < 10,
          f"Source Sample again: the voice plays its sample ({eng_back}, {tone:.2f} Hz, 440 expected)")


@phase("20")
def macro_cv_phase(sim):
    print("== 20: the CV matrix on the Macro Osc: Harmonics, Timbre, Morph, Decay, and the model per trigger")
    img = card_image(sim, "20")
    loud = lambda cmd: r.loud(cmd)
    REL = "gate:1=off"
    MO = REL + " tab:play idle press idle fwd:9 press idle"   # Voice 1 > Source
    BACK = "long idle long idle long idle"
    r = Run(sim, img, "20-macro-cv")
    r.do("wait:2500 idle")
    ON = "gate:{0}=off wait:100 gate:{0}=on wait:300"

    def macro(v, cmd):
        res = r.do(cmd + " state")
        vo = (res.states[-1].get("voices") or [{}, {}])[v] if res and res.states else {}
        return vo.get("macro") or {}, vo.get("panel_macro")

    PRESET = "gate:1=off tab:preset idle press idle"
    r.do(f"{PRESET} fwd:4 idle press idle fwd:1 press idle")      # Reset
    r.do(f"{MO} press fwd:1 press {BACK}")                  # voice 0: Macro Osc (Virtual Analog, 50 %)
    got = {}
    sounds_of = {}
    MO1 = "Voice 1: Macro Osc"
    for i, what in enumerate(("harmonics", "timbre", "morph", "decay")):
        matrix_set(r, 3, MO1, "V1 " + ("Osc Decay" if what == "decay" else what.capitalize()), None if i else 100)
        got[what] = [macro(0, f"cv:3={cv} {ON.format(1)}")[0].get(what, -1) for cv in (0, 1536, 2048, 2560, 4095)]
        sounds_of[what] = [loud(f"cv:3={cv}") for cv in (0, 4095)]
        others = macro(0, f"cv:3=4095 {ON.format(1)}")[0]
        got[what].append(all(abs(others.get(k, -1) - 0.5) < 0.001 for k in ("harmonics", "timbre", "morph", "decay") if k != what))
    matrix_set(r, 3, amount=50)
    half = macro(0, f"cv:3=3072 {ON.format(1)}")[0].get("decay", -1)      # +0.5 of full scale, 50 %: +25 %
    matrix_set(r, 3, amount=-50)                            # the CV turned round: -25 %
    neg = [macro(0, f"cv:3={cv} {ON.format(1)}")[0].get("decay", -1) for cv in (3072, 2048, 0)]
    matrix_set(r, 3, MO1, "V1 Model", 100)
    at = lambda n: 2048 + round(n * 2048 / 23)              # n models up
    first = macro(0, f"cv:3={at(3)} {ON.format(1)} wait:700")        # Virtual Analog (8) + 3: Granular
    held = macro(0, f"cv:3={at(-1)} wait:300")              # the CV moves, no trigger: still Granular
    struck = macro(0, ON.format(1) + " wait:700")                         # the next trigger takes it: Chiptune
    ends = [macro(0, f"cv:3={cv} {ON.format(1)}")[0].get("model") for cv in (0, 4095, 2048)]
    # voice 1's own (the last destination): voice 0's model stays the menu's
    r.do(f"gate:1=off tab:play idle fwd:1 press idle fwd:9 press idle press fwd:1 press {BACK}")
    matrix_set(r, 3, "Voice 2: Macro Osc", "V2 Model")
    v1 = macro(1, f"cv:3={at(3)} {ON.format(2)}")
    v0 = macro(0, ON.format(1))[0].get("model")
    r.do("gate:1=off gate:2=off cv:3=off")
    r.do(f"{PRESET} fwd:4 idle press idle fwd:1 press idle")
    r.finish()
    want = [0.0, 0.25, 0.5, 0.75, 1.0]
    for what, g in got.items():
        check(all(abs(a - b) < 0.001 for a, b in zip(g, want)) and g[5],
              f"CV 3 on V1 {what}: -/0/+ around the menu's 50 %, limited, the others unmoved ({g})")
    differ = [w for w, (a, b) in sounds_of.items() if a and b and max(a) > 100 and max(b) > 100 and a != b]
    check(len(differ) == 4, f"each of them changes the sound ({differ})")
    check(abs(half - 0.75) < 0.001, f"amount 50 %: half as far ({half})")
    check(all(abs(a - b) < 0.001 for a, b in zip(neg, (0.25, 0.5, 1.0))),
          f"amount -50 %: as far the other way, the middle stays ({neg})")
    check(first[0].get("model") == 11 and first[1] == "Granular",
          f"a CV on V1 Model: 3 models up, the play screen names it ({first[0].get('model')}, {first[1]!r})")
    check(held[0].get("model") == 11 and struck[0].get("model") == 7 and struck[1] == "Chiptune",
          f"the model changes only at a trigger ({held[0].get('model')}, then {struck[0].get('model')} {struck[1]!r})")
    check(ends == [0, 23, 8], f"its ends and middle: the first, the last and the menu's model ({ends})")
    check(v1[0].get("model") == 11 and v0 == 8, f"V2 Model moves voice 2 only ({v1[0].get('model')}, voice 1 {v0})")


@phase("21")
def menus_phase(sim):
    print("== 21: the menus: a quick second press in Presets and Banks; Trigger left by a long press")
    img = card_image(sim, "21")
    r = Run(sim, img, "21-menus")
    r.do("wait:2500 idle")

    def menu_after(cmd):
        res = r.do(cmd + " state")
        return res.states[-1].get("menu_name") if res and res.states else None

    # no idle between the presses: the second comes before the page's list is read (400 ms)
    quick = [menu_after("tab:preset idle fwd:1 press press fwd:1 bwd:1 wait:700"),      # Banks: Load, its list
             menu_after("tab:preset idle fwd:1 press fwd:1 press wait:700"),            # Banks: New
             menu_after("tab:preset idle press press fwd:1 bwd:1 wait:700"),            # Presets: Load, its list
             menu_after("tab:preset idle press fwd:2 press wait:700")]                  # Presets: New

    # on the Voice page's Filter row: a press opens the page, a long press goes back to Play
    holds = [menu_after(f"tab:play idle press idle fwd:10 press:{ms} idle") for ms in (300, 480)]

    def held(v):
        """voice v still sounds long after a short trigger: Latch"""
        res = r.do(f"tab:main gate:{v + 1}=on wait:200 gate:{v + 1}=off wait:3500 state")
        return res.states[-1]["voices"][v]["reader"]["adsr"] != 0 if res and res.states else None

    latch = []
    for v in (0, 1):
        page = f"tab:play idle fwd:{v} press idle" if v else "tab:play idle press idle"
        latch.append(held(v))                                           # Gate
        r.do(f"{page} fwd:8 press fwd:1 long idle")                           # to Latch, left by a long press
        latch.append(held(v))
        r.do(f"{page} fwd:8 press bwd:1 long idle")                           # back to Gate (the next trigger ends it)
        r.do(f"gate:{v + 1}=on wait:200 gate:{v + 1}=off wait:3500")
        latch.append(held(v))

    # Settings > Long Press: 1 s, at once and after a restart; then 0.4 s again
    def set_long(turn):
        """turns the row's value and stores it; the time in use while Settings is still open"""
        st = last("tab:more idle")
        for _ in range(6):
            if (st := last("press idle")).get("menu_name") == "settings":
                break
            st = last("long idle fwd:1")
        ms = last(f"fwd:5 press {turn} press idle").get("long_press_ms")
        r.do("long idle long idle")
        return ms

    last = lambda cmd: r.last(cmd)

    def one_second():
        """held 0.7 s and 1.2 s on the Filter row; and a page's list, which need not wait a second"""
        names = [menu_after(f"tab:play idle press idle fwd:10 press:{ms} idle") for ms in (700, 1200)]
        res = r.do("tab:preset idle press:100 wait:350 shot wait:900 shot")
        lists = [sh[1].rgb[320 * 45 * 3:] for sh in res.shots] if res else []
        return names + [len(lists) == 2 and lists[0] == lists[1] and any(lists[0])]
    first = last("tab:main").get("long_press_ms")
    turned = set_long("fwd:4")
    slow = [one_second()]
    r.do("tab:main")
    r.finish()
    r = Run(sim, img, "21-long-press")
    r.do("wait:2500 idle")
    slow.append(one_second())
    # the shortest, 0.25 s
    r.do("tab:main")
    quarter = set_long("bwd:6")
    brief = [menu_after(f"tab:play idle press idle fwd:10 press:{ms} idle") for ms in (150, 350)]
    r.do("tab:main")
    back = set_long("fwd:2")
    again = [menu_after(f"tab:play idle press idle fwd:10 press:{ms} idle") for ms in (300, 480)]
    r.finish()
    stored = json.load(open(find(export(sim, img, "card-21"), "CONFIG.JSN")))["settings"].get("long_press")
    check(first == 400 and turned == 1000 and slow == [["filter", "play", True]] * 2,
          f"Settings > Long Press 1 s: 0.7 s is a press, 1.2 s a long press, also after a restart ({first}, {turned}, {slow})")
    check(quarter == 250 and brief == ["filter", "play"],
          f"0.25 s: held 0.15 s it is a press, 0.35 s a long press ({quarter}, {brief})")
    check(back == 400 and again == ["filter", "play"] and stored == 400,
          f"and 0.4 s again ({back}, {again}, stored {stored})")
    check(holds == ["filter", "play"], f"held for 300 ms it is a press, for 480 ms a long press ({holds})")
    check(quick == ["preset_b", "preset_bank_new", "preset_p", "preset_new"],
          f"a press before the list is read: no crash, the page goes on ({quick})")
    check(latch == [False, True, False] * 2, f"Trigger applies as it is turned, on both voices ({latch})")


@phase("22")
def titles_phase(sim):
    print("== 22: which voice a page sets; the sounds' names on the play screen")
    img = card_image(sim, "22")
    area = lambda cmd, *box: r.area(cmd, *box)
    r = Run(sim, img, "22-titles")
    r.do("wait:2500 idle")

    TITLE = (262, 22, 320, 38)                      # the right of the first row
    titles = {}
    for page, row in (("voice", 0), ("macro_osc", 9), ("filter", 10), ("adsr", 11), ("distortion", 12)):
        for v in (0, 1):
            go = "tab:play idle " + (f"fwd:{v} " if v else "") + "press idle"
            if row:
                go += f" fwd:{row} press idle"
            t = area(go, *TITLE)
            # the first row's value turned there and back: the title is drawn again
            turned = area("press fwd:1 idle", *TITLE)
            back = area("bwd:1 press idle", *TITLE)
            titles[page, v] = (t, t is not None and t == turned == back)
        r.do("long idle")
    t0, t1 = titles["voice", 0][0], titles["voice", 1][0]
    e0, e1 = titles["adsr", 0][0], titles["adsr", 1][0]     # (its title: Envelope 1, Envelope 2)
    same = e0 != e1 and all(titles[k][0] == ((e1 if k[1] else e0) if k[0] == "adsr" else t1 if k[1] else t0) and titles[k][1] for k in titles)
    plain = area("tab:play idle fwd:2 press idle press idle", *TITLE)           # Delay: its own title

    def play_names():
        res = r.do("tab:main idle wait:2500 state")
        return [v.get("sound") for v in res.states[-1]["voices"]] if res and res.states else []

    long_name = "a_very_long_name_for_a_sound_that_does_not_fit_on_the_line_1234"
    web("PUT", "/drop_sample", tone_raw(440, 1), {"Name": long_name})
    f1, _ = choose_for_slot(r, 1, "fs", "610124")
    f2, _ = choose_for_slot(r, 2, "user", long_name)
    names = play_names()
    r.do(f"shot:{OUT}/22-play-screen.png")

    # Voice > Source with a sample: its waveform, the start (green) and the loop (red) over it
    BOX = (10, 141, 311, 217)                       # 301 columns
    def column(box, x, colour):
        return box is not None and all(box[(y * 301 + x) * 3:(y * 301 + x) * 3 + 3] == bytes(colour) for y in range(76))
    GREEN, RED, WAVE = (0, 255, 0), (252, 0, 0), bytes((90, 150, 210))
    single = area("tab:play idle press idle fwd:9 press idle", *BOX)
    loop = area("fwd:2 press fwd:1 press fwd:1 press fwd:80 press fwd:1 idle", *BOX)     # Mode: Loop, Start 10 %
    moved = area(f"press fwd:320 idle shot:{OUT}/22-source-sample.png", *BOX)            # Loop Start 40 %
    back = area("bwd:320 idle", *BOX)
    r.do("press idle bwd:1 press bwd:80 press bwd:1 press bwd:1 press idle long idle long idle long idle")
    waves = sum(single[i:i + 3] == WAVE for i in range(0, len(single), 3)) if single else 0
    r.finish()
    check(waves > 300 and column(single, 0, GREEN) and column(single, 300, RED),
          f"Voice > Source with a sample: its waveform ({waves} pixels), the start and the loop's end over it")
    check(column(loop, 30, GREEN) and moved is not None and moved != loop and any(column(moved, x, RED) for x in range(1, 300))
          and back == loop, "the loop's start moves over the waveform, which is whole again behind it")
    check(t0 and t1 and t0 != t1 and any(t0) and same,
          "each page of a voice says which: Voice, Source, Filter, Envelope, Distortion, also after its first value turns "
          f"({[k for k in titles if not titles[k][1] or titles[k][0] != (t1 if k[1] else t0)]})")
    check(plain is not None and any(plain) and plain not in (t0, t1), "the Delay page has a title of its own")
    check(f1 and f2 and names == ["Snare_211201_5", long_name[:63]],
          f"the play screen names the sounds: a Freesound title, a file's name ({names})")


@phase("23")
def confirm_phase(sim):
    print("== 23: Preset and Banks ask before Delete, Save over a preset, and Reset")
    img = card_image(sim, "23")
    r = Run(sim, img, "23-confirm")
    r.do("wait:2500 idle")
    PRE, BNK = "tab:preset idle press idle", "tab:preset idle fwd:1 press idle"

    def card():
        """the presets in the card's bank now"""
        res = r.do("tab:main idle get:/BANKS/DEFAULT.JSN")
        try:
            return {p["presetName"]: p for p in json.loads(res.files[0][1])["bank"]}
        except (AttributeError, IndexError, ValueError, KeyError):
            return {}

    def asked(cmd):
        res = r.do(cmd + " state")
        b = (res.states[-1].get("browser") or {}) if res and res.states else {}
        return b.get("name"), b.get("index")

    # a preset "1" (New)
    r.do(f"{PRE} fwd:2 press idle type:1 key:save idle")
    made = card()
    load_now(r, f"{PRE} press idle press idle")                                # Load the first: "1" is not the loaded one
    # Delete "1": asked, No, then a long press; still there. Then Yes
    q_del = asked(f"{PRE} bwd:2 press idle fwd:1 press idle")
    r.do(f"shot:{OUT}/23-ask.png press idle press idle fwd:1 long idle")
    kept = card()
    q_yes = asked(f"{PRE} bwd:2 press idle fwd:1 press idle fwd:1")
    r.do("press idle wait:1200")
    gone = card()
    # Save over the first: No leaves it as it was, Yes stores the changed volume
    r.do("tab:play idle press idle press bwd:7 press idle")
    r.do(f"{PRE} fwd:1 press idle press idle press idle")
    s_no = card()
    q_save = asked(f"{PRE} fwd:1 press idle press idle fwd:1")
    r.do("press idle wait:1200")
    s_yes = card()
    # Reset, also pressed before the list is read: No, then Yes (nothing on the card changes)
    q_reset = asked("tab:preset idle press bwd:1 press wait:900")
    r.do("press idle")
    q_reset2 = asked(f"{PRE} bwd:1 press idle fwd:1")
    r.do("press idle wait:1200")
    after = card()
    # a bank "1": New, Delete: No, then Yes
    banks = []
    r.do(f"{BNK} fwd:1 press idle type:1 key:save idle")
    for answer in ("press", "fwd:1 press"):
        banks.append(asked(f"{BNK} bwd:1 press idle press idle"))     # (by name: "1" is before DEFAULT)
        r.do(f"{answer} idle wait:1200")
        res = r.do("tab:main" + (" get:/BANKS/1.JSN" if answer == "press" else ""))
        banks.append(len(res.files) if res else None)
    r.finish()
    bank_left = find(export(sim, img, "card-23"), "BANKS/1.JSN")
    first = next(iter(made), None)
    check("1" in made and "1" in kept and "1" not in gone and q_del == ("Delete 1?", 0) and q_yes == ("Delete 1?", 1),
          f"Delete asks, starting on No; No and a long press keep the preset, Yes deletes it ({q_del}, {list(kept)}, {list(gone)})")
    check(bool(gone) and s_no == gone and s_yes != gone and list(s_yes) == list(gone) and q_save == (f"Save over {first}?", 1),
          f"Save asks: No leaves the preset, Yes stores the new settings ({q_save})")
    check(q_reset == ("Reset all settings?", 0) and q_reset2 == ("Reset all settings?", 1) and after == s_yes,
          f"Reset asks, also before the list is read ({q_reset}, {q_reset2})")
    check(banks == [("Delete bank 1?", 0), 1, ("Delete bank 1?", 0), 0] and not bank_left,
          f"a bank's Delete asks: No keeps it, Yes deletes it ({banks}, {bank_left})")


@phase("46")
def preset_sounds_phase(sim):
    print("== 46: presets hold the voices' sounds; Load asks about changes that are not saved; the sends on the Voice page")
    img = card_image(sim, "46")
    r = Run(sim, img, "46-preset-sounds")
    r.do("wait:2500 idle")
    PRE = "tab:preset idle press idle"
    for n, f in (("ps_one", 440), ("ps_two", 880), ("ps_new", 660)):
        web("PUT", "/drop_sample", tone_raw(f, 1), {"Name": n})

    last = lambda cmd: r.last(cmd)

    def slots(st):
        return [x.get("name") for x in st.get("slots") or []]

    def put_sounds(a, b):
        codes = [web_json("POST", f"/api/slots?slot={i}&kind=user&name={n}")[0] for i, n in ((1, a), (2, b))]
        return codes == [200, 200]

    def load_named(name, answer="fwd:1 press"):
        """Load that preset: (the question's text or "", the state afterwards)"""
        res = r.do("tab:main idle get:/BANKS/DEFAULT.JSN")      # (its place in the list)
        names = [p.get("presetName") for p in json.loads(res.files[0][1])["bank"]] if res and res.files else []
        at = names.index(name) if name in names else 0
        r.do(f"{PRE} press idle" + (f" fwd:{at} idle" if at else ""))
        q = (last("press idle").get("browser") or {}).get("name") or ""
        if q.startswith("Not saved!"):
            return q, last(f"{answer} idle wait:1300")
        return "", last("wait:1300")                              # (the state's slots: up to a second old)
    ok_put = put_sounds("ps_one", "ps_two")
    r.do(f"{PRE} fwd:2 press idle type:s1 key:save idle")            # New: "s1": one, two
    s1 = last("tab:main idle wait:1300")
    ok_put = put_sounds("ps_two", "ps_one") and ok_put
    changed = last("tab:main idle")                                   # another sound: unsaved
    r.do(f"{PRE} fwd:2 press idle type:s2 key:save idle")            # New: "s2": two, one
    clean_q, back1 = load_named("s1")                                 # nothing unsaved: not asked
    r.do("tab:play idle press idle press fwd:3 press idle")          # the volume changed
    no_q, stayed = load_named("s2", "press")                          # asked: No
    yes_q, loaded2 = load_named("s2")                                 # asked: Yes
    # a sound renamed on the web page: its presets follow; one deleted: said, the voice keeps its own
    r.do("tab:main idle")
    load_named("s2")
    busy, _ = web_json("PUT", "/api/sounds?name=ps_one&to=ps_uno")   # the Presets page holds the bank: refused
    r.do("tab:main idle")
    ren, _ = web_json("PUT", "/api/sounds?name=ps_one&to=ps_uno")
    _, back2 = load_named("s1")
    ok_put = put_sounds("ps_new", "ps_new") and ok_put
    dele, _ = web_json("DELETE", "/api/sounds?name=ps_uno")
    _, gone = load_named("s1")
    # Reset, then Load: not asked (Reset did)
    r.do(f"{PRE} bwd:1 press idle fwd:1 press idle wait:800")
    reset_q, _ = load_named("s2")
    # the sends: the reverb's on the Voice page, the same value on the Reverb page; the delay's likewise
    r.do(f"{PRE} bwd:1 press idle fwd:1 press idle wait:800 tab:main idle")
    r.do("tab:play idle fwd:1 press idle fwd:6 press fwd:4 press idle")            # Voice 2 > Reverb Send
    r.do(f"shot:{OUT}/46-voice.png")
    rev = (last("").get("reverb") or {})
    r.do("tab:play idle fwd:2 press idle press idle fwd:8 press fwd:3 press idle")  # Effects > Delay > V2 Send
    r.do(f"shot:{OUT}/46-delay.png")
    r.do(f"{PRE} fwd:2 press idle type:s3 key:save idle")            # New: "s3", read from the card below
    # (the phases after this one start as before: Reset, the first preset loaded)
    r.do(f"{PRE} bwd:1 press idle fwd:1 press idle wait:800")
    r.do(f"{PRE} press idle press idle wait:800")
    r.finish()
    s3 = next((p["paramData"] for p in json.load(open(find(export(sim, img, "card-46"), "BANKS/DEFAULT.JSN")))["bank"]
               if p.get("presetName") == "s3"), {})
    dly, attack = (s3.get("voiceParameters") or [{}] * 2)[1].get("delay_send"), (s3.get("envelopes") or [{}])[0].get("attack")
    check(ok_put and slots(s1) == ["ps_one", "ps_two"] and s1.get("unsaved") is False and changed.get("unsaved") is True,
          f"another sound in a slot shows as unsaved ({ok_put}, {slots(s1)}, {s1.get('unsaved')}, {changed.get('unsaved')})")
    check(clean_q == "" and slots(back1) == ["ps_one", "ps_two"] and back1.get("preset_now") == "s1" and back1.get("unsaved") is False,
          f"a preset brings its two sounds back; nothing unsaved: not asked ({clean_q!r}, {slots(back1)})")
    check(no_q == "Not saved! Load s2?" and stayed.get("preset_now") == "s1" and slots(stayed) == ["ps_one", "ps_two"]
          and stayed.get("unsaved") is True,
          f"changes not saved: Load asks, No keeps everything ({no_q!r}, {stayed.get('preset_now')}, {slots(stayed)})")
    check(yes_q == no_q and loaded2.get("preset_now") == "s2" and slots(loaded2) == ["ps_two", "ps_one"],
          f"Yes loads it, with its sounds ({loaded2.get('preset_now')}, {slots(loaded2)})")
    check(busy == 409 and ren == 200 and slots(back2) == ["ps_uno", "ps_two"] and back2.get("unsaved") is False,
          f"a renamed sound: the presets follow; not while Presets is open ({busy}, {ren}, {slots(back2)})")
    check(dele == 200 and (gone.get("browser") or {}).get("name") == "Not on the card: ps_uno"
          and slots(gone) == ["ps_new", "ps_two"] and gone.get("unsaved") is True,
          f"a deleted one: said, voice 1 keeps its sound ({dele}, {gone.get('browser')}, {slots(gone)})")
    check(reset_q == "", f"after a Reset, Load does not ask ({reset_q!r})")
    check(rev.get("send_v2") == 4 and dly == "3", f"the sends on the Voice and Delay pages ({rev}, {dly})")
    check(attack == "2", f"after a Reset the attack is fast ({attack} ms)")


@phase("47")
def live_phase(sim):
    print("== 47: the main screen held: the Live page: values, choosing and loading presets")
    img = card_image(sim, "47")
    r = Run(sim, img, "47-live")
    r.do("wait:2500 idle")
    PRE = "tab:preset idle press idle"
    for n, f in (("lv_one", 440), ("lv_two", 880)):
        web("PUT", "/drop_sample", tone_raw(f, 1), {"Name": n})

    last = lambda cmd: r.last(cmd)

    def shown(st):
        b = st.get("browser") or {}
        return b.get("name"), b.get("index"), b.get("count")

    def slots(st):
        return [x.get("name") for x in st.get("slots") or []]
    r.do(f"{PRE} bwd:1 press idle fwd:1 press idle wait:800 tab:main idle")         # Reset
    web_json("POST", "/api/slots?slot=1&kind=user&name=lv_one")
    web_json("POST", "/api/slots?slot=2&kind=user&name=lv_two")
    r.do(f"{PRE} fwd:2 press idle type:l1 key:save idle")            # New: "l1"
    web_json("POST", "/api/slots?slot=1&kind=user&name=lv_two")
    r.do(f"{PRE} fwd:2 press idle type:l2 key:save idle")            # New: "l2", the last in the bank
    r.do("tab:main idle long idle")
    opened = last(f"shot:{OUT}/47-live.png")
    # the values, from the preset's row on: voice 1's four, then voice 2's
    turned = last("fwd:1 press bwd:5 press fwd:1 press bwd:3 press fwd:1 press fwd:4 press fwd:1 press fwd:6 press "
                  "fwd:1 press bwd:9 press fwd:3 press fwd:2 press idle")
    r.do(f"shot:{OUT}/47-turned.png")
    vs = turned.get("voice_settings") or [{}, {}]
    rev = turned.get("reverb") or {}
    # the preset: turning only chooses; a press: not saved, said; another: loaded, still there for the next
    chosen = last("fwd:1 press idle bwd:1 idle")
    said = last("press idle")
    r.do(f"shot:{OUT}/47-not-saved.png")
    turned_away = last("fwd:1 bwd:1 idle")                                          # turned: asked again
    said2 = last("press idle")
    loaded = last("press idle wait:800")
    following = last("fwd:1 press idle wait:800")                                   # nothing to lose: at once
    r.do("long idle")
    released = last("").get("menu_name")
    left = last("long idle").get("menu_name")
    web_json("DELETE", "/api/sounds?name=lv_one")                                   # (no voice has it now)
    missing = last("long idle press idle bwd:1 press idle wait:800")
    # the output's meter, and CLIP: a sound near full scale at Volume 200 %, then nothing
    def out(cmd):
        """blocks over full scale; the clock's corner is red; how far the meter's bars go, 0 to 1"""
        res = r.do(cmd + " shot state")
        if not res or not res.shots or not res.states: return None
        s = res.shots[-1][1]
        px = lambda x, y: tuple(s.rgb[(y * s.w + x) * 3:][:3])
        corner = sum(p[0] > 180 and p[1] < 90 for p in (px(x, 5) for x in range(262, 316)))
        bar = [px(x, 225) for x in range(40, s.w - 9)]
        return res.states[-1].get("out_clips"), corner > 20, round(sum(max(p) > 150 for p in bar) / len(bar), 2)
    web("PUT", "/drop_sample", tone_raw(441, 3, 32000), {"Name": "lv_loud"})
    web_json("POST", "/api/slots?slot=1&kind=user&name=lv_loud")
    r.do("tab:main idle long idle")
    meter = [out("wait:2500"), out("gate:1=on wait:900"), out("fwd:1 press fwd:200 press wait:900"), out("gate:1=off wait:4500")]
    r.do(f"shot:{OUT}/47-out.png long idle long idle tab:main idle")
    web_json("POST", "/api/slots?slot=1&kind=user&name=lv_two")
    web_json("DELETE", "/api/sounds?name=lv_loud")
    r.do(f"{PRE} bwd:1 press idle fwd:1 press idle wait:800")                       # Reset, the first preset:
    r.do(f"{PRE} press idle press idle wait:800")                                   # as before this phase
    r.finish()
    check(opened.get("menu_name") == "live" and shown(opened)[0] == "l2", f"held, the main screen opens Live ({opened.get('menu_name')}, {shown(opened)})")
    check([v.get("volume") for v in vs] == [95, 91] and vs[0].get("filter", {}).get("cutoff") != vs[1].get("filter", {}).get("cutoff")
          and (rev.get("send_v1"), rev.get("send_v2")) == (6, 2) and turned.get("unsaved") is True,
          f"its rows set volume, cutoff and the sends ({[v.get('volume') for v in vs]}, {rev})")
    check(shown(chosen)[0] == "l1" and chosen.get("preset_now") == "l2" and shown(chosen)[1] == shown(chosen)[2] - 2,
          f"turning only chooses a preset ({shown(chosen)}, in use {chosen.get('preset_now')})")
    check(shown(said)[0] == shown(said2)[0] == "Not saved! Press to load l1" and said.get("preset_now") == "l2"
          and shown(turned_away)[0] == "l1" and turned_away.get("preset_now") == "l2",
          f"changes not saved: said first, turning takes it back ({shown(said)}, {shown(turned_away)})")
    check(loaded.get("preset_now") == "l1" and slots(loaded) == ["lv_one", "lv_two"] and loaded.get("unsaved") is False
          and (loaded.get("voice_settings") or [{}])[0].get("volume") == 100,
          f"the second press loads it, with its sounds ({loaded.get('preset_now')}, {slots(loaded)})")
    check(following.get("preset_now") == "l2" and slots(following) == ["lv_two", "lv_two"],
          f"the next one: a turn and a press ({following.get('preset_now')}, {slots(following)})")
    check((released, left) == ("live", "main"), f"held: the row is released, then back to the main screen ({released}, {left})")
    check(shown(missing)[0] == "Not on the card: lv_one" and slots(missing) == ["lv_two", "lv_two"] and missing.get("preset_now") == "l1",
          f"a missing sound is said ({shown(missing)}, {slots(missing)})")
    ok = all(meter)
    check(ok and not meter[0][1] and meter[0][2] < 0.05 and not meter[1][1] and meter[1][0] == meter[0][0] and meter[1][2] > 0.85,
          f"the output's meter: empty, then near its end with a loud sound, no CLIP ({meter[:2]})")
    check(ok and meter[2][0] > meter[1][0] and meter[2][1], f"Volume at 200 %: over full scale, CLIP ({meter[2]})")
    check(ok and not meter[3][1] and meter[3][2] < 0.05, f"silent again: CLIP goes out ({meter[3]})")


@phase("24")
def matrix_press_phase(sim):
    print("== 24: CV Matrix: a destination applies on the press, not while turning; a long press puts the old one back")
    img = card_image(sim, "24")
    area = lambda cmd, *box: r.area(cmd, *box)
    r = Run(sim, img, "24-matrix-press")
    r.do("wait:2500 idle")
    r.do("tab:preset idle press idle fwd:4 idle press idle fwd:1 press idle")      # Reset
    r.do("tab:play idle press idle fwd:9 press idle press fwd:1 press idle")        # voice 0: Macro Osc, all 50 %
    MTX_AT = "tab:play idle bwd:1 press idle fwd:2 press fwd:2 press idle"           # CV 3's destination: the groups
    r.do("cv:3=4095")
    matrix_set(r, 3, "Voice 1: Macro Osc", "V1 Harmonics", 100)
    r.do("gate:1=on wait:400")

    def plays(cmd):
        """what voice 0's Macro Osc plays of Harmonics and Timbre"""
        res = r.do(cmd + " wait:400 state")
        mo = res.states[-1]["voices"][0].get("macro") or {} if res and res.states else {}
        return round(mo.get("harmonics", -1), 2), round(mo.get("timbre", -1), 2)

    start = plays("wait:100")
    turning = plays(f"{MTX_AT} press idle fwd:1")       # the list on Harmonics: Timbre framed, Harmonics plays
    pressed = plays("press")
    far = plays("press idle press idle fwd:2")          # on past others: Timbre still plays
    undone = plays("long idle long idle")               # the groups, then the page: nothing changed
    again = plays("tab:main wait:200")
    kept = plays(f"{MTX_AT} press idle press")          # chosen again: the same
    shared = r.do(f"tab:play idle bwd:1 press idle fwd:3 press fwd:2 press idle fwd:2 press idle fwd:1 press idle state")
    st_shared = shared.states[-1] if shared and shared.states else {}
    r.do("tab:main")
    matrix_set(r, 4, "None")
    none = plays(f"{MTX_AT} bwd:2 press")               # None
    # the page draws each CV's bar, and again when the CV moves
    bar = [area(f"{c} wait:600", 55, 75, 104, 105) for c in ("cv:3=0", "cv:3=0", "cv:3=3000")]
    r.do("gate:1=off cv:3=off")
    r.finish()
    H, T, N = (1.0, 0.5), (0.5, 1.0), (0.5, 0.5)
    check(start == H and turning == H and pressed == T,
          f"V1 Harmonics plays on while V1 Timbre is turned to, which the press applies ({start}, {turning}, {pressed})")
    check((far, undone, again, kept) == (T,) * 4,
          f"a long press keeps the old destination ({far}, {undone}, {again}, {kept})")
    check(not (st_shared.get("browser") or {}).get("name"),
          f"a destination another CV has can be chosen too ({st_shared.get('browser')})")
    check(None not in bar and bar[0] == bar[1] != bar[2], "CV Matrix shows the live CV")
    check(none == N, f"None applied by the press ends it ({none})")


@phase("25")
def unsaved_phase(sim):
    print("== 25: the * at the preset's name: settings changed since it was loaded or saved")
    img = card_image(sim, "25")
    area = lambda cmd, *box: r.area(cmd, *box)
    r = Run(sim, img, "25-unsaved")
    r.do("wait:2500 idle")

    def preset_now(cmd):
        res = r.do(cmd + " state")
        st = res.states[-1] if res and res.states else {}
        return st.get("preset_now"), st.get("unsaved")

    def star_drawn(cmd):
        """the pixels of the preset's line after cmd: (on the play screen, on the Preset page)"""
        play = area(f"{cmd} tab:main idle", 0, 225, 320, 240)
        return play, area("tab:preset idle press idle", 0, 48, 320, 62)

    PRE = "tab:preset idle press idle"
    load_now(r, f"{PRE} press idle press idle wait:1200")                                  # Load the first
    first = preset_now("tab:main")
    look = star_drawn("")
    VOL = "tab:play idle press idle press {} press long idle"
    # each kind of setting: there and back is not a change
    seen = {}
    for what, there, back in (
            ("voice", VOL.format("bwd:2"), VOL.format("fwd:2")),
            ("delay", "tab:play idle fwd:2 press idle press idle fwd:5 press fwd:1 press idle",
                      "tab:play idle fwd:2 press idle press idle fwd:5 press bwd:1 press idle"),
            ("matrix", "tab:play idle bwd:1 press idle fwd:3 press fwd:2 press idle fwd:1 press idle press idle",
                       "tab:play idle bwd:1 press idle fwd:3 press fwd:2 press idle bwd:1 press idle")):
        seen[what] = (preset_now(there)[1], preset_now(back)[1])
    changed = preset_now(VOL.format("bwd:2"))
    look_changed = star_drawn("")
    saved = preset_now(f"{PRE} fwd:1 press idle press idle fwd:1 press idle wait:1200")     # Save over it
    look_saved = star_drawn("")
    reset = preset_now(f"{PRE} bwd:1 press idle fwd:1 press idle wait:1200")                # Reset
    loaded = preset_now(f"{PRE} press idle press idle wait:1200")
    refused = preset_now(VOL.format("bwd:2"))
    new = preset_now(f"{PRE} fwd:2 press idle type:1 key:save idle")                        # New: "1"
    r.do(VOL.format("bwd:2"))
    # New with a name that is there already: refused, the preset in use and its * stay
    twice = preset_now(f"{PRE} fwd:2 press idle type:1 key:save idle long idle")
    # Save over another preset: that one is in use then, as after New
    other = preset_now(f"{PRE} fwd:1 press idle press idle fwd:1 press idle wait:1200")
    r.do("long idle long idle long idle long idle wait:500")
    r.finish()
    r = Run(sim, img, "25-restart")
    boot = preset_now("wait:4000 idle")
    r.finish()
    name = first[0]
    check(bool(name) and first[1] is False and all(v == (True, False) for v in seen.values()),
          f"a changed voice, delay or matrix setting shows as unsaved, turned back it does not ({first}, {seen})")
    check(changed == (name, True) and saved == (name, False) and reset == (name, True) and loaded == (name, False),
          f"unsaved after a change and after Reset, not after Save or Load ({changed}, {saved}, {reset}, {loaded})")
    check(None not in look and look == look_saved and look[0] != look_changed[0] and look[1] != look_changed[1],
          "the * is drawn on the play screen and on the Preset page, and goes with Save")
    check(refused[1] is True and new == ("1", False) and twice == ("1", True) and other == (name, False),
          f"New and Save make the preset the one in use; a refused name does not ({new}, {twice}, {other})")
    check(boot == (name, False), f"after a restart: the same preset, nothing unsaved ({boot})")


@phase("26")
def messages_phase(sim):
    print("== 26: messages when something is refused, the sound list of Slot, slots set from the web page")
    img = card_image(sim, "26")
    area = lambda cmd, *box: r.area(cmd, *box)
    PRE = "tab:preset idle press idle"
    r = Run(sim, img, "26-slots")
    r.do("wait:2500 idle")

    last = lambda cmd: r.last(cmd)

    def shown(cmd):
        return (last(cmd).get("browser") or {}).get("name")
    load_now(r, f"{PRE} press idle press idle wait:1200")                                  # Load the first
    name = last("").get("preset_now")
    inuse = shown(f"{PRE} fwd:3 press idle press idle")                               # Delete it
    back = shown("fwd:1 idle")
    still = last("long idle long idle")
    # Speed: every click shows; a long press lets go of the value, then leaves
    SPEED = (150, 82, 320, 99)
    page = last("tab:play idle press idle fwd:4 press idle").get("menu_name")
    steps = [area(c, *SPEED) for c in ("", "bwd:1 idle", "bwd:1 idle", "fwd:2 idle")]
    one = last("long idle").get("menu_name")
    two = last("long idle").get("menu_name")
    check(inuse == "This preset is in use" and back == "" and still.get("preset_now") == name,
          f"deleting the preset in use says why not ({inuse!r}, {back!r})")
    check(page == "voice" and None not in steps and len(set(steps[:3])) == 3 and steps[3] == steps[0],
          "Speed shows each step")
    check((one, two) == ("voice", "play"), f"a long press on Voice releases the value first ({one}, {two})")

    # the web page's calls
    code0, web0 = web_json("GET", "/api/slots")
    code, body = web("PUT", "/drop_sample", tone_raw(440, 0.5), {"Name": "ci_slot"})
    put = web_json("POST", "/api/slots?slot=2&kind=user&name=ci_slot")
    at_once = last("idle").get("slots", [{}, {}])[1]
    bad = [web("POST", "/api/slots?" + q)[0] for q in
           ("slot=3&kind=user&name=ci_slot", "slot=1&kind=user&name=..%2FCONFIG", "slot=1&kind=x&name=ci_slot",
            "slot=1&kind=freesound&name=12ab", "slot=1", "slot=1&kind=user&name=nope", "slot=1&kind=freesound&name=424242")]
    r.do("gate:2=off wait:100 gate:2=on rec:300 audio gate:2=off")
    slot_audio = r.audio()
    # while Settings holds CONFIG.JSN, and a Freesound sound that has to be decoded first
    r.do("tab:more idle press idle rm:/RAW/578526.RAW")
    dec = web_json("POST", "/api/slots?slot=1&kind=freesound&name=578526")
    busy = web("POST", "/api/slots?slot=1&kind=user&name=ci_slot")[0] if dec[1] and dec[1].get("decoding") else None
    for _ in range(150):
        time.sleep(0.2)
        code1, web1 = web_json("GET", "/api/slots")
        if web1 and not web1.get("decoding"):
            break
    r.do("long idle long idle")                                                     # Settings writes it back
    after = last("idle").get("slots", [{}, {}])
    # the list: by title, on the slot's sound; the user's sounds
    fs_list = open_sounds(r, 1, "fs").get("browser") or {}
    shown_list = open_sounds(r, 1, "user").get("browser") or {}
    r.do("long idle long idle long idle")
    r.finish()
    check(code0 == 200 and len((web0 or {}).get("slots", [])) == 2 and web0.get("decoding") is False,
          f"GET /api/slots names the two slots' sounds ({code0}, {web0})")
    check(put == (200, {"decoding": False}) and at_once == {"name": "ci_slot", "file": "/USR/ci_slot.RAW"},
          f"a sound put in slot 2 from the web page is there at once ({put}, {at_once})")
    check(bool(slot_audio) and sounds(slot_audio[0]), "and voice 2 plays it")
    check(bad == [400] * 5 + [404] * 2, f"unusable requests are refused ({bad})")
    check(dec == (200, {"decoding": True}) and busy in (200, 409) and web1 and not web1.get("failed"),
          f"a Freesound sound without its RAW is decoded first ({dec}, {busy}, {web1})")
    check(after[0].get("file") == "/RAW/578526.RAW" and after[1].get("name") == "ci_slot",
          f"leaving Settings does not undo it ({after})")
    check(fs_list.get("name") == "578526" and shown_list.get("count", 0) >= 1,
          f"Slot's lists open, on the slot's sound ({fs_list}, {shown_list})")

    # no sounds at all: said, not silently back
    d = export(sim, img, "card-26")
    r = Run(sim, img, "26-empty")
    r.do("wait:2500 idle")
    usr = find(d, "USR")
    for f in sorted(os.listdir(usr)) if usr else []:
        if f.upper().endswith(".RAW"):
            r.do(f"rm:/USR/{f}")
    empty = open_sounds(r, 1, "user")
    empty_back = last("press idle").get("menu_name")
    r.finish()
    check(empty.get("menu_name") == "slot_user" and (empty.get("browser") or {}).get("count") == 0 and empty_back == "macro_osc",
          f"User without sounds says so ({empty.get('menu_name')}, {empty.get('browser')}, {empty_back})")


@phase("27")
def wifi_phase(sim):
    print("== 27: a negative amount in a preset; Settings > SSID: the networks found")
    img = card_image(sim, "27")
    last = lambda cmd: r.last(cmd)
    PRE = "tab:preset idle press idle"
    r = Run(sim, img, "27-wifi")
    r.do("wait:2500 idle")
    r.do(f"{PRE} fwd:4 idle press idle fwd:1 press idle")                          # Reset
    r.do("tab:play idle press idle fwd:9 press idle press fwd:1 press idle")        # voice 1: Macro Osc
    matrix_set(r, 3, "Voice 1: Macro Osc", "V1 Timbre", -50)

    def timbre(cmd):
        mo = last(f"gate:1=off tab:main {cmd} cv:3=4095 gate:1=on wait:400")["voices"][0].get("macro") or {}
        return round(mo.get("timbre", -1), 2)
    set_to = timbre("")
    r.do(f"gate:1=off {PRE} fwd:1 press idle press idle fwd:1 press idle wait:1200")  # Save over the first
    r.do(f"{PRE} fwd:4 idle press idle fwd:1 press idle")                          # Reset
    r.do("tab:play idle press idle fwd:9 press idle press fwd:1 press idle")
    no_cv = timbre("")
    load_now(r, f"gate:1=off {PRE} press idle press idle wait:1200")                        # Load
    loaded = timbre("")
    r.do("gate:1=off cv:3=off")
    before = last("tab:more idle press idle")
    searching = last("press idle")
    found = last("wait:1600 fwd:1 idle")
    asks = last("press idle").get("menu_name")                                      # its password
    typed = last("type:ab key:save idle").get("menu_name")                          # two characters, Save
    opened = last("press idle wait:1600 fwd:2 idle press idle")                     # an open one: no password
    back = last("press idle long idle").get("menu_name")                             # left while searching
    r.do("long idle tab:main idle")
    r.finish()
    cfg = json.load(open(find(export(sim, img, "card-27"), "CONFIG.JSN")))["settings"]
    check((set_to, no_cv, loaded) == (0, 0.5, 0), f"a negative amount is kept in a preset ({set_to}, {no_cv}, {loaded})")
    names = [(x.get("browser") or {}).get("name") for x in (searching, found)]
    check(before.get("menu_name") == "settings" and names == ["Type the name", "SimNet"] and
          (found.get("browser") or {}).get("count") == 4, f"SSID lists the networks found ({names})")
    check(asks == "settings_input" and typed == "settings", f"one with a password asks for it ({asks}, {typed})")
    check(opened.get("menu_name") == "settings" and back == "settings" and
          cfg["ssid"] == "Cafe (guests)" and cfg["passwd"] == "",
          f"an open one is taken as it is and saved on leaving ({opened.get('menu_name')}, {back}, {cfg['ssid']!r})")


@phase("28")
def sound_edit_phase(sim):
    print("== 28: sounds renamed and deleted from the web page")
    img = card_image(sim, "28")
    last = lambda cmd: r.last(cmd)
    r = Run(sim, img, "28-sound-edit")
    r.do("wait:2500 idle")
    for n in ("ci_one", "ci_two"):
        web("PUT", "/drop_sample", tone_raw(440, 0.3), {"Name": n})
    web("POST", "/api/slots?slot=1&kind=user&name=ci_one")

    def edit(method, q):
        return web(method, "/api/sounds?" + q)[0]
    r.do("tab:more idle press idle")                     # Settings holds CONFIG.JSN
    renamed = edit("PUT", "name=ci_one&to=ci_new")
    r.do("long idle")                                    # and writes it back
    slot = last("long idle").get("slots", [{}])[0]
    r.do("rec:300 gate:1=200 audio")
    heard = r.audio()
    refused = [edit("PUT", "name=ci_new&to=ci_two"), edit("DELETE", "name=ci_new"), edit("DELETE", "name=nope"),
               edit("PUT", "name=ci_two"), edit("PUT", "name=ci_two&to=..%2Fx"), edit("DELETE", "name=..%2FCONFIG")]
    listed = open_sounds(r, 1, "user").get("browser") or {}
    gone = edit("DELETE", "name=ci_two")                 # while the module lists it
    listed2 = last("idle").get("browser") or {}
    r.do("long idle tab:rec idle bwd:1 press idle")      # Rec > Edit > a sound open in the editor
    in_editor = last("press wait:500 idle").get("menu_name")
    busy = edit("PUT", "name=ci_new&to=ci_x")
    r.do("long idle long idle long idle")
    names = [x["name"] for x in web_json("GET", "/api/sounds")[1]["sounds"]]
    r.finish()
    check(renamed == 200 and slot == {"name": "ci_new", "file": "/USR/ci_new.RAW"} and bool(heard) and sounds(heard[-1]),
          f"a renamed sound stays in its slot and plays, also with Settings open ({renamed}, {slot})")
    check(refused == [409, 409, 404, 400, 400, 400], f"a taken name, a sound in a slot and bad names are refused ({refused})")
    check(gone == 200 and listed.get("count", 0) - 1 == listed2.get("count") and "ci_two" not in names and "ci_new" in names,
          f"a deleted sound is gone, from the module's open list too ({gone}, {listed}, {listed2}, {names})")
    check(in_editor == "wave" and busy == 409, f"not while the module's editor is open ({in_editor}, {busy})")


@phase("29")
def distortion_phase(sim):
    print("== 29: the distortion: types, drive, keep level, its CV, presets")
    img = card_image(sim, "29")
    loud = lambda cmd: r.loud(cmd)
    r = Run(sim, img, "29-distortion")
    r.do("wait:2500 idle")
    web("PUT", "/drop_sample", tone_raw(440, 20), {"Name": "ci_dist"})
    web("POST", "/api/slots?slot=1&kind=user&name=ci_dist")
    r.do("tab:preset idle press idle fwd:4 idle press idle fwd:1 press idle wait:800 long idle long idle")    # Reset: as if run alone
    r.do("tab:play idle press idle fwd:8 press fwd:1 press")          # Trigger: On/off
    PAGE = "tab:play idle press idle"
    BACK = "long idle long idle"

    def rms_at(cmd, ms=400):
        r.do(f"{cmd} gate:1=100 wait:300 rec:{ms} audio gate:1=100 wait:300")
        rows = r.audio()[-1][3:-1]
        return sum(x[1] for x in rows) / len(rows) / 32768 if rows else 0.0

    def set_row(row, turn):
        return f"{PAGE} fwd:12 press idle {f'fwd:{row} ' if row else ''}press {turn} press idle long idle {BACK}"
    def curve(gain):                                            # Soft's loudness, calculated
        ys = []
        for k in range(1000):
            x = max(-3.0, min(3.0, gain * off * math.sqrt(2) * math.sin(2 * math.pi * k / 1000)))
            ys.append((x * (27 + x * x) / (27 + 9 * x * x)) ** 2)
        return math.sqrt(sum(ys) / len(ys))

    def drive_gain(step):                                       # the Drive's steps, 0 to 410, as a gain
        return 1 + step * 4 / 255 if step <= 255 else 5 * 4 ** ((step - 255) / 75) if step <= 330 \
            else 20 * 5 ** ((step - 330) / 80)

    def kept_at(kind, gain):
        """the loudness with Keep Level: the one that brings a sine of half the full level back
        to where it was (at most twice as loud), without the shape's offset"""
        def soft_curve(x):
            x = max(-3.0, min(3.0, x))
            return x * (27 + x * x) / (27 + 9 * x * x)

        def loud(peak):
            ys = []
            for k in range(1000):
                x = gain * peak * math.sin(2 * math.pi * k / 1000)
                if kind == "fold":
                    t = (x / 4 + 0.25) % 1 * 4
                    p = t - 1 if t < 2 else 3 - t
                    ys.append(p * (1.5 - 0.5 * p * p))
                else:
                    b = 0.6 + 0.25 * gain * peak if kind == "warm" else 0
                    ys.append(soft_curve(x + b) - soft_curve(b))
            m = sum(ys) / len(ys)
            return math.sqrt(sum((y - m) ** 2 for y in ys) / len(ys))
        return min(2.0, 0.5 / math.sqrt(2) / loud(0.5)) * loud(off * math.sqrt(2))
    off = rms_at(set_row(0, "bwd:9"))
    soft = [rms_at(set_row(0, "fwd:1")), rms_at(set_row(1, "fwd:255")), rms_at(set_row(1, "fwd:75")), rms_at(set_row(1, "fwd:90"))]
    want = [curve(1), curve(5), curve(20), curve(100)]
    check(all(abs(a / b - 1) < 0.03 for a, b in zip(soft, want)),
          f"Soft at Drive 1, 5, 20 and 100 as calculated ({[round(x, 3) for x in soft]}, {[round(x, 3) for x in want]})")
    kept = rms_at(set_row(3, "fwd:1"))
    check(off < kept < 0.45 < soft[3], f"Keep Level takes the loudness back ({kept:.3f}, off {off:.3f}, without {soft[3]:.3f})")
    # (Crush at full Drive takes 441 samples a second of the 440 Hz tone: a beat of 1 Hz, silent for
    # 0.17 s twice in it. 0.4 s of it could be nearly all silence, when the recording began at
    # another moment than usual: a whole beat)
    rest = [rms_at(set_row(0, "fwd:1"), ms) for ms in (400, 400, 1100)]
    check(all(0.1 < x < 0.5 for x in rest), f"Warm, Fold and Crush sound ({[round(x, 3) for x in rest]})")
    # Keep Level: at Drive 5 each type at its own calculated loudness (the firmware's table)
    r.do(set_row(0, "bwd:1") + " " + set_row(1, "bwd:155"))        # (Fold first: Crush's Drive turns the other way)
    at5 = [rms_at(""), rms_at(set_row(0, "bwd:1")), rms_at(set_row(0, "bwd:1"))]
    want5 = [kept_at(k, 5) for k in ("fold", "warm", "soft")]
    check(all(abs(a / b - 1) < 0.05 for a, b in zip(at5, want5)),
          f"Keep Level at Drive 5: Fold, Warm and Soft as calculated ({[round(x, 3) for x in at5]}, {[round(x, 3) for x in want5]})")
    r.do(set_row(0, "bwd:9") + " " + set_row(0, "fwd:1") + " " + set_row(3, "fwd:1") + " " + set_row(1, "bwd:410"))
    matrix_set(r, 3, "Voice 1", "V1 Drive", 100)
    up = [rms_at(f"cv:3={v}") for v in (0, 4095)]
    # with Keep Level too: its level follows the CV, also between the Drive's steps
    r.do(set_row(3, "fwd:1"))
    moved = [rms_at(f"cv:3={v}") for v in (0, 1024, 2560)]
    r.do(set_row(0, "fwd:2"))
    moved += [rms_at(f"cv:3={v}") for v in (0, 1024)]
    want_moved = [kept_at(k, drive_gain(v / 4095 * 410)) for k, v in
                  (("soft", 0), ("soft", 1024), ("soft", 2560), ("fold", 0), ("fold", 1024))]
    check(all(abs(a / b - 1) < 0.05 for a, b in zip(moved, want_moved)),
          f"Keep Level with a CV on the Drive: as calculated ({[round(x, 3) for x in moved]}, {[round(x, 3) for x in want_moved]})")
    r.do(set_row(0, "bwd:2") + " " + set_row(3, "fwd:1"))
    r.do(set_row(1, "fwd:410"))
    matrix_set(r, 3, amount=-100)
    down = [rms_at(f"cv:3={v}") for v in (0, 4095)]
    check(all(abs(a / b - 1) < 0.04 for a, b in zip(up + down, [want[0], want[3], want[3], want[0]])),
          f"a CV raises the Drive, a negative amount lowers it ({[round(x, 3) for x in up + down]})")
    matrix_set(r, 3, "None")
    r.finish()


@phase("30")
def input_speed_phase(sim):
    print("== 30: turned fast, values take bigger steps; the text entry (groups, Save/Delete/Cancel, wrapping)")
    img = card_image(sim, "30")
    r = Run(sim, img, "30-input")
    r.do("wait:2500 idle")

    last = lambda cmd: r.last(cmd)

    def v1(cmd, key):
        return (last(cmd).get("voice_settings") or [{}])[0].get(key)
    vol0 = v1("tab:play idle press idle press idle", "volume")       # Voice 1 > Volume selected
    slow = v1("bwd:5", "volume")
    fast = v1("fbwd:6", "volume")
    faster = v1("ffwd:14", "volume")
    pitch0 = v1("press idle fwd:2 press idle", "pitch")                     # Pitch: semitones, one a click
    pitch1 = v1("fbwd:3", "pitch")
    r.do("ffwd:3 press idle long idle")
    check(slow == vol0 - 5, f"turned slowly, a click is one step ({vol0} -> {slow})")
    check(None not in (fast, faster) and slow - fast >= 15 and faster - fast >= 60,
          f"turned fast, bigger steps, bigger still after 10 clicks ({slow} -> {fast} -> {faster})")
    check(pitch1 == pitch0 - 3, f"semitones stay one a click when turned fast ({pitch0} -> {pitch1})")

    # Preset > New: the keyboard starts on "q" (QWERTY); one click back is Save, round the other way
    def te(cmd):
        return last(cmd).get("text_entry") or {}
    start = te("tab:preset idle press idle fwd:2 press idle")
    wrapped = [te("bwd:1").get("at"), te("bwd:1").get("at"), te("fwd:2").get("at")]
    # two presses whose first long-press timer runs out as the second comes: two letters (it
    # was taken for the second one's long press, and closed the entry)
    twice = te("press2")
    r.do("key:delete key:delete")
    typed = te("type:ab12x key:delete").get("text")
    saved = last("key:save idle wait:500")
    # Settings > Password: capitals, digits and symbols are groups of their own; Save, then
    # leaving Settings stores it
    old = " ".join(["key:delete"] * len("mypasswd"))              # (ci-card's)
    pw = te(f"tab:more idle press idle fwd:1 press idle {old} type:Pa$s%20w0rd! idle").get("text")
    r.do("key:save idle long idle long idle wait:500")
    # Cancel leaves the setting as it was
    cancelled = last("tab:more idle press idle fwd:1 press idle type:x key:cancel idle")
    r.do("long idle long idle wait:500")
    # Bank names: at most 8 characters
    bank = te("tab:preset idle fwd:1 press idle fwd:1 press idle type:abcdefgh").get("text")
    more = last("type:i")
    r.do("long idle long idle long idle")
    r.finish()
    cfg = json.load(open(find(export(sim, img, "card-30"), "CONFIG.JSN")))["settings"]
    check(start.get("text") == "" and start.get("at") == "q" and wrapped == ["save", "delete", "q"],
          f"the keyboard starts on q, Save is one click back ({start}, {wrapped})")
    check(twice.get("text") == "qq", f"a quick second press is not a long press ({twice})")
    check(typed == "ab12" and saved.get("menu_name") == "preset_p" and saved.get("preset_now") == "ab12",
          f"typed ab12x, x deleted, saved: a preset named ab12 ({typed!r}, {saved.get('menu_name')}, {saved.get('preset_now')})")
    check(pw == "Pa$s w0rd!" and cfg.get("passwd") == "Pa$s w0rd!",
          f"capitals, digits, symbols and a space in a password ({pw!r}, {cfg.get('passwd')!r})")
    check(cancelled.get("menu_name") == "settings", f"Cancel goes back ({cancelled.get('menu_name')})")
    check(bank == "abcdefgh" and (more.get("text_entry") or {}).get("text") == "abcdefgh",
          f"a bank name stops at 8 characters ({bank!r}, {(more.get('text_entry') or {}).get('text')!r})")


@phase("31")
def ui_phase(sim):
    print("== 31: the About page's QR code, rows without effect dimmed, the place kept, the WiFi mark, "
          "Settings > Preview")
    img = card_image(sim, "31")
    r = Run(sim, img, "31-first")
    r.do("wait:2500 idle")
    first = choose_for_slot(r, 1, "fs", "578526")               # (decoded: Preview plays only what is)
    r.finish()
    check(first[0], f"578526 is decoded ({first[1] or 'each screen as expected'})")
    r = Run(sim, img, "31-ui")
    r.do("wait:2500 idle")

    last = lambda cmd: r.last(cmd)

    def screen(cmd):
        res = r.do(cmd + " shot")
        return res.shots[-1][1].rgb if res and res.shots else None

    def px(rgb, x, y):
        o = (y * 320 + x) * 3
        return tuple(rgb[o:o + 3])

    def near(c, want, tol=6):
        return all(abs(a - b) <= tol for a, b in zip(c, want))

    def count(rgb, want, x0=0, y0=24, x1=320, y1=240):
        """pixels of colour want in the area (the menus' area: below the top bar)"""
        return sum(1 for y in range(y0, y1) for x in range(x0, x1) if rgb and near(px(rgb, x, y), want))
    DIM, WHITE, CYAN = (80, 80, 80), (255, 255, 255), (0, 255, 255)

    def cursor_row(rgb):
        """the top of the cyan frame round the cursor's row label (left half), or None"""
        ys = [y for y in range(24, 240) for x in range(0, 6) if rgb and near(px(rgb, x, y), CYAN)]
        return min(ys) if ys else None

    # More > About, its third page: a QR code. Its modules are read off the screen: three finder
    # patterns and the timing rows where the standard puts them, at a whole number of pixels each
    qr = screen("tab:more idle fwd:2 press idle fwd:2 idle")
    top = next((y for y in range(40, 240) if qr and sum(near(px(qr, x, y), WHITE) for x in range(320)) > 120), None)
    layout = None
    if top is not None:
        xs = [x for x in range(320) if near(px(qr, x, top), WHITE)]
        x0, side = xs[0], xs[-1] - xs[0] + 1
        for n in (21, 25, 29):
            if side % (n + 4):
                continue
            k = side // (n + 4)

            def dark(mx, my):
                return near(px(qr, x0 + (mx + 2) * k + k // 2, top + (my + 2) * k + k // 2), (0, 0, 0), 40)

            def finder(cx, cy):
                return all(dark(cx + dx, cy + dy) == (max(abs(dx), abs(dy)) != 2)
                           for dy in range(-3, 4) for dx in range(-3, 4))
            timing = all(dark(i, 6) == (i % 2 == 0) and dark(6, i) == (i % 2 == 0) for i in range(8, n - 8))
            if finder(3, 3) and finder(n - 4, 3) and finder(3, n - 4) and timing:
                layout = (n, k)
    check(layout is not None and layout[1] >= 4,
          f"About's third page: a QR code ({layout and f'{layout[0]} modules, {layout[1]} px each'}: "
          "finder patterns and timing rows in place)")
    r.do("long idle long idle")

    # Rec: Threshold dimmed except with Start: Threshold (Start turned once round its four values)
    # (Start's five values once round; only the Threshold row's band is counted: Monitor dims too)
    dims = [count(screen("tab:rec idle fwd:2 press idle" if i == 0 else "fwd:1 idle"), DIM, 0, 66, 160, 90) > 0
            for i in range(6)]
    r.do("long idle long idle")
    check(dims.count(False) == 1 and dims[0] == dims[5],
          f"Rec: Threshold dimmed with every Start but Threshold ({dims})")

    # voice 2: Sound dimmed on the Voice page for Macro Osc; the Source page, nothing dimmed: six rows
    # for a sample (its play mode, a frame below them), nine for the Macro Osc
    st = last("tab:play idle fwd:1 press idle")
    macro = (st.get("voices") or [{}, {}])[1].get("engine") == "Macro Osc"
    vdim = count(screen("idle"), DIM) > 0
    page = screen("fwd:9 press idle")
    mdim = count(page, DIM) > 0
    sixth, ninth = (count(page, (192, 192, 192), 8, y, 150, y + 14) > 0 for y in (104, 152))
    r.do("long idle long idle long idle")
    check(vdim == macro and not mdim and sixth and ninth == macro,
          f"voice 2 ({'Macro Osc' if macro else 'sample'}): rows without effect dimmed "
          f"(Voice page {vdim}, Source page {mdim}); Source has a sixth row: {sixth}, a ninth: {ninth}")

    # CV Matrix: CV 1 and 2 (set in Voice) dimmed
    check(count(screen("tab:play idle bwd:1 press idle"), DIM) > 0, "CV Matrix: CV 1 and 2 dimmed (set in Voice)")
    r.do("long idle long idle")

    # a page keeps its row while the menus stay in its tab; the main menu forgets it
    at3 = cursor_row(screen("tab:play idle press idle fwd:3 idle"))
    kept = cursor_row(screen("long idle press idle"))
    low = screen("bwd:4 idle")                                  # from row 3 round to the last row, Distortion
    ys = [y for y in range(24, 240) if low and near(px(low, 2, y), CYAN)]
    check(len(ys) == 15 and ys[-1] < 239, f"the Voice page's last row is whole on the screen ({ys[:1]} to {ys[-1:]})")
    forgot = cursor_row(screen("tab:main idle tab:play idle press idle"))
    r.do("long idle long idle")
    check(at3 is not None and kept == at3 and forgot is not None and forgot < at3,
          f"Voice keeps its row in the tab ({at3} -> {kept}), forgets it from the main menu ({forgot})")

    # Get > User: the web page's address
    user = screen("tab:sample idle fwd:3 press idle")
    check(count(user, CYAN, 0, 40, 320, 120) > 50, "Get > User: the web page's address, in cyan")
    r.do("long idle long idle")

    # the top bar's WiFi mark: three bars lit at -55 dBm
    bar = screen("idle")
    lit = [any(near(px(bar, x, y), WHITE) for y in range(0, 22)) for x in (245, 247, 249)] if bar else None
    check(lit == [True, True, True], f"the WiFi mark: three bars at -55 dBm ({lit})")

    # Settings > Preview: off, turning in Slot's Freesound list plays nothing; on, the framed
    # sound plays once the turning stops; a long press stops it
    def fs_list():
        return open_sounds(r, 1, "fs")

    def toggle_preview():
        """Settings > Preview turned over and stored (the More list keeps its row: About, above)"""
        st = last("tab:more idle")
        for _ in range(3):
            if (st := last("press idle")).get("menu_name") == "settings":
                break
            st = last("long idle fwd:1")
        r.do("fwd:6 press fwd:1 long idle long idle")
    st = fs_list()
    n = (st.get("browser") or {}).get("count", 0)
    off = [(last("fwd:1 wait:800").get("preview") or {}).get("file") for _ in range(2)]
    r.do("long idle long idle long idle")
    toggle_preview()
    st = fs_list()
    played = []
    for _ in range(max(n, 1)):
        st = last("fwd:1 wait:800")
        played.append(((st.get("browser") or {}).get("name"), (st.get("preview") or {}).get("file")))
    stopped = last("long idle").get("preview") or {}
    r.do("long idle long idle")
    toggle_preview()                                                                  # off again
    r.finish()
    cfg = json.load(open(find(export(sim, img, "card-31"), "CONFIG.JSN")))["settings"]
    check(n >= 2 and off == ["", ""], f"Preview off: turning plays nothing ({n} sounds, {off})")
    check(any(f == f"/RAW/{nm}.RAW" for nm, f in played) and
          all(f in [""] + [f"/RAW/{p}.RAW" for p, _ in played] for _, f in played),
          f"Preview on: the framed sound plays after turning ({played})")
    check(stopped.get("playing") is False, f"a long press stops it ({stopped})")
    check(cfg.get("preview") is False and any(f for _, f in played),
          f"Settings > Preview is stored in CONFIG.JSN (on, then off again: {cfg.get('preview')!r})")


@phase("32")
def why_phase(sim):
    print("== 32: Preset and Banks say why: a full bank before typing, an empty or damaged bank")
    img = card_image(sim, "32")
    r = Run(sim, img, "32-why")
    r.do("wait:2500 idle")

    last = lambda cmd: r.last(cmd)

    def said(cmd):
        return (last(cmd).get("browser") or {}).get("name")
    # banks of the card's files: 30 copies of the bank in use's first preset, none, not JSON
    res = r.do("get:/BANKS/DEFAULT.JSN")
    first = json.loads(res.files[0][1])["bank"][0] if res and res.files else None
    files = {"ZFULL": json.dumps({"bank": [first] * 30}).encode(), "ZEMPTY": b'{"bank": []}', "ZBAD": b"{not json"}
    for n, data in files.items():
        path = os.path.join(OUT, f"32-{n}.JSN")
        open(path, "wb").write(data)
        r.do(f"put:/BANKS/{n}.JSN={path}")

    def load_bank(name):
        r.do("tab:preset idle fwd:1 press idle press idle")
        found = turn_to(r, name)
        load_now(r, "press")
        return found and said("")
    before = last("").get("preset_now")
    empty = load_bank("ZEMPTY")
    bad = load_bank("ZBAD")
    still = last("long idle long idle").get("preset_now")
    load_bank("ZFULL")
    full = said("long idle long idle tab:preset idle press idle fwd:2 press idle")
    page = last("").get("menu_name")
    load_bank("default")        # (the list shows the bank's name in lower case)
    bank_after = last("").get("bank")
    for n in files:
        r.do(f"rm:/BANKS/{n}.JSN")
    r.do("long idle long idle")
    r.finish()
    check(bank_after == "default", f"the default bank back in use before the test banks go ({bank_after!r})")
    check(empty == "The bank has no presets" and bad == "The bank cannot be read",
          f"Banks > Load of an empty or damaged bank says why ({empty!r}, {bad!r})")
    check(still == before, f"and the preset in use stays ({before!r} -> {still!r})")
    check(full == "The bank is full (30 presets)" and page == "preset_p",
          f"Preset > New in a full bank says so before the keyboard ({full!r}, {page})")


@phase("33")
def resample_phase(sim):
    print("== 33: resampling: a voice alone, raw, a note played into a sample (Start: Play), "
          "the recording put into a slot (Then)")
    img = card_image(sim, "33")
    r = Run(sim, img, "33-resample")
    r.do("wait:2500 idle")

    last = lambda cmd: r.last(cmd)

    # voice 1 plays the Macro Osc (its low-pass gate: each strike pings it)
    if ((last("").get("voices") or [{}])[0]).get("engine") != "Macro Osc":
        r.do("tab:play idle press idle fwd:9 press idle press fwd:1 press long idle long idle long idle")
    eng = ((last("").get("voices") or [{}])[0]).get("engine")
    # its volume up (the preset loaded by now may have it at 0)
    vol = ((last("tab:play idle press idle press ffwd:40 press long idle long idle long idle")
            .get("voice_settings") or [{}])[0]).get("volume")
    STRIKES = " ".join(["gate:1=on wait:150 gate:1=off wait:100"] * 6)
    ok_set = [rec_set(r, "then_slot", 0), rec_set(r, "start", "press"), rec_set(r, "max_s", 5)]

    # a voice alone: voice 2 is silent while only voice 1 plays; voice 1 is heard
    ok_set.append(rec_set(r, "source", "voice 2 raw"))
    v2, _ = record(r, STRIKES + " press")
    ok_set.append(rec_set(r, "source", "voice 1"))
    v1, _ = record(r, STRIKES + " press")
    # Start: Play, voice 1 raw: the note from the first block, for Max length (5 s)
    ok_set += [rec_set(r, "source", "voice 1 raw"), rec_set(r, "start", "play")]
    play, _ = record(r, "wait:5500")
    # Then: Slot 2: the recording goes into slot 2
    ok_set += [rec_set(r, "source", "output"), rec_set(r, "start", "press"), rec_set(r, "then_slot", 2)]
    then, slots = record(r, STRIKES + " press wait:1500")
    slots_later = [x.get("name") for x in last("wait:1200").get("slots") or []]
    ok_set += [rec_set(r, "then_slot", 0), rec_set(r, "source", "input")]
    r.do("long idle long idle")
    r.finish()
    d = export(sim, img, "card-33")

    check(eng == "Macro Osc" and (vol or 0) > 50 and all(ok_set),
          f"voice 1 on the Macro Osc, volume {vol}, the Rec settings set ({eng}, {ok_set})")
    L2, _ = audio_of(d, v2)
    L1, _ = audio_of(d, v1)
    check(v2.get("state") == "done" and len(L2) > 0 and rms_of(L2) < 30,
          f"Source Voice 2 raw: silent while only voice 1 plays (RMS {rms_of(L2):.0f})")
    check(v1.get("state") == "done" and rms_of(L1) > 300, f"Source Voice 1: voice 1 is heard (RMS {rms_of(L1):.0f})")
    Lp, Rp = audio_of(d, play)
    jsn = find(d, f"USR/{play.get('name')}.JSN") if play.get("name") else None
    src = json.load(open(jsn)).get("source") if jsn else None
    check(play.get("state") == "done" and len(Lp) == 5 * OUT_RATE and rms_of(Lp[:441]) > 300 and src == "voice 1 raw",
          f"Start Play, Voice 1 raw: the note from its first 10 ms, 5 s, described as {src!r} "
          f"({len(Lp)} frames, first 10 ms RMS {rms_of(Lp[:441]):.0f})")
    check(then.get("state") == "done" and len(slots_later) > 1 and slots_later[1] == then.get("name"),
          f"Then Slot 2: {then.get('name')} is in slot 2 ({slots_later})")


@phase("34")
def crush_phase(sim):
    print("== 34: Crush: Bits, Snap (whole samples held hard), its steps smoothed without Snap; presets")
    img = card_image(sim, "34")
    last = lambda cmd: r.last(cmd)
    r = Run(sim, img, "34-crush")
    r.do("wait:2500 idle")
    web("PUT", "/drop_sample", tone_raw(440, 20), {"Name": "ci_crush"})      # 440 Hz, 0.24 of full scale
    web("POST", "/api/slots?slot=1&kind=user&name=ci_crush")
    r.do("tab:preset idle press idle fwd:4 idle press idle fwd:1 press idle wait:800 long idle long idle")    # Reset

    def dist_row(row, turn):
        return (f"tab:play idle press idle fwd:12 press idle {f'fwd:{row} ' if row else ''}press {turn} press idle "
                "long idle long idle long idle")
    # Crush; Drive step 191: 4.00, so Snap holds every value 4 samples (11.025 kHz); Bits 4 (the
    # tone's peak, 0.24, in steps of 1/8: five values)
    # (for Crush clockwise is cleaner: a higher rate, more bits; so both are turned back here)
    r.do(dist_row(0, "fwd:4") + " " + dist_row(1, "bwd:191") + " " + dist_row(4, "bwd:13") + " " + dist_row(5, "fwd:1"))
    vs = (last("").get("voice_settings") or [{}])[0]
    ok_set = [rec_set(r, "source", "voice 1"), rec_set(r, "start", "play"), rec_set(r, "then_slot", 0), rec_set(r, "max_s", 5)]
    snap, _ = record(r, "wait:5500")
    r.do(dist_row(5, "fwd:1"))                                  # Snap off
    smooth, _ = record(r, "wait:5500")
    # Mix: a new sound is all distorted (100 %); at 0 the clean tone
    r.do(dist_row(2, "bwd:100"))
    mix_vs = (last("").get("voice_settings") or [{}])[0]
    clean, _ = record(r, "wait:5500")
    r.do(dist_row(2, "fwd:100"))
    r.do(dist_row(0, "bwd:9"))                                  # Off again
    ok_set.append(rec_set(r, "source", "input"))
    r.do("long idle long idle")
    r.finish()
    d = export(sim, img, "card-34")                             # (audio_of's)

    def runs(x):
        out, n = [], 1
        for a, b in zip(x, x[1:]):
            if a == b:
                n += 1
            else:
                out.append(n)
                n = 1
        return out
    Ls, _ = audio_of(d, snap)
    Lm, _ = audio_of(d, smooth)
    mid_s, mid_m = Ls[44100:88200], Lm[44100:88200]
    rs = runs(mid_s)[1:-1]
    check(vs.get("dist_type") == 4 and vs.get("dist_bits") == 4 and vs.get("dist_snap") is True and vs.get("drive") == 191
          and all(ok_set), f"Crush, Drive step 191, Bits 4, Snap on, recording voice 1 ({vs}, {ok_set})")
    check(len(mid_s) > 0 and len(set(mid_s)) <= 5 and rms_of(mid_s) > 1000,
          f"Bits 4: five values at most for this tone ({sorted(set(mid_s))[:8]})")
    check(len(rs) > 100 and sum(1 for n in rs if n % 4 == 0) >= 0.98 * len(rs),
          f"Snap: each value held a whole 4 samples ({sum(1 for n in rs if n % 4 == 0)} of {len(rs)} runs)")
    check(len(mid_m) > 0 and len(set(mid_m)) > 20 and rms_of(mid_m) > 1000,
          f"without Snap the steps are smoothed (values between the five: {len(set(mid_m))} different)")
    Lc, _ = audio_of(d, clean)
    mid_c = Lc[44100:88200]
    steps = max([abs(a - 2 * b + c) for a, b, c in zip(mid_c, mid_c[1:], mid_c[2:])] or [9999])     # (a 440 Hz sine of 7864: 31)
    check(vs.get("dist_mix") == 100 and mix_vs.get("dist_mix") == 0 and mix_vs.get("dist_type") == 4 and rms_of(mid_c) > 1000 and steps < 60,
          f"Mix: 100 % to begin with; at 0 % the clean tone ({vs.get('dist_mix')}, {mix_vs.get('dist_mix')}, RMS {rms_of(mid_c):.0f}, its bends up to {steps})")


@phase("35")
def reverb_phase(sim):
    print("== 35: Effects > Reverb (Clouds' reverb): a tail after the note, a send per voice; presets; the Delay's echoes")
    img = card_image(sim, "35")
    r = Run(sim, img, "35-reverb")
    r.do("wait:2500 idle")
    web("PUT", "/drop_sample", tone_raw(440, 0.3), {"Name": "ci_rev"})       # a 0.3 s note
    web("POST", "/api/slots?slot=1&kind=user&name=ci_rev")
    RESET = "tab:preset idle press idle fwd:4 idle press idle fwd:1 press idle wait:800 long idle long idle"
    r.do(RESET)
    REV = "tab:play idle fwd:2 press idle fwd:2 press idle"     # Effects > Reverb, row 0 Active
    BACK = "long idle long idle long idle"

    def note(gate=1, ms=1500):
        """the left channel's RMS per window (50 ms) from a 300 ms gate"""
        res = r.do(f"rec:{ms} gate:{gate}=300 audio")
        rows = [a[2] for a in res.audio][0] if res and res.audio else []
        return [x[1] for x in rows]
    dry = note()
    r.do(f"{REV} press fwd:1 press idle fwd:5 press fwd:100 press idle {BACK}")    # Active, V1 Send 100 %
    def reverb_state():
        res = r.do("state")
        return ((res.states[-1] if res and res.states else {}).get("reverb") or {})
    rv = reverb_state()
    wet = note()
    r.do(RESET)
    rv_reset = reverb_state()
    # voice 2's own send: its note has a tail, voice 1's has none
    web("POST", "/api/slots?slot=2&kind=user&name=ci_rev")
    r.do(f"{REV} press fwd:1 press idle fwd:6 press fwd:100 press idle {BACK}")    # Active, V2 Send 100 %
    rv2 = reverb_state()
    wet2 = note(2)
    r.do("wait:4000")                                           # (its tail dies away)
    dry1 = note(1)
    # the Delay: 500 ms, Volume 50 %, Feedback 32 %, voice 1's Delay Send 100 %: echoes as loud
    # as the note (left and right, 100 %, times the Volume), then 32 % of it
    r.do(RESET)
    r.do(f"tab:play idle press idle fwd:5 press fwd:100 press idle {BACK}")
    no_echo = note(1, 2000)
    r.do(f"tab:play idle fwd:2 press idle press idle press fwd:1 press idle fwd:2 press fwd:125 press idle {BACK}")
    echo = note(1, 2000)
    r.do(f"wait:3000 tab:play idle press idle fwd:5 press bwd:50 press idle {BACK}")    # its Delay Send 50 %
    half = note(1, 2000)
    matrix_set(r, 4, "Voice 1", "V1 Delay Send", 100)
    r.do("cv:4=2048 wait:3000")                                 # and half of that by CV 4
    quarter = note(1, 2000)
    r.do("cv:4=0 wait:3000")
    shut = note(1, 2000)
    r.do("cv:4=off")
    r.finish()
    tail = lambda w: sorted(w[9:20])[5] if len(w) >= 20 else -1     # 150 to 700 ms after the note
    check(rv.get("active") is True and rv.get("send_v1") == 100, f"the Reverb page: Active, V1 Send 100 % ({rv})")
    check(max(dry[:6], default=0) > 1000 and tail(dry) == 0, f"without it the note stops ({dry[:12]})")
    check(tail(wet) > 300, f"with it a tail follows the note (median RMS {tail(wet)}: {[round(v) for v in wet[:20]]})")
    check(rv2.get("send_v2") == 100 and rv2.get("send_v1") == 0 and tail(wet2) > 300 and tail(dry1) == 0,
          f"V2 Send 100 %: voice 2's note has a tail (median RMS {tail(wet2)}), voice 1's not ({tail(dry1)})")
    at = lambda w, ms: sorted(w[ms // 50:ms // 50 + 5])[2] if len(w) >= 40 else -1      # a median over 250 ms
    e0, e1, e2 = at(echo, 50), at(echo, 550), at(echo, 1050)
    check(e0 > 1000 and at(no_echo, 550) == 0 and 0.9 < e1 / e0 < 1.1 and 0.27 < e2 / e0 < 0.37
          and min(echo[7:10]) < 0.02 * e0,
          f"the Delay: the note again after 500 ms, then at 32 % ({e0}, {e1}, {e2}; silent between: {min(echo[7:10], default=-1)}), "
          f"nothing when it is off ({at(no_echo, 550)})")
    share = [round(at(w, 550) / max(at(w, 50), 1), 3) for w in (half, quarter, shut)]
    check(0.45 < share[0] < 0.55 and 0.2 < share[1] < 0.3 and share[2] < 0.02,
          f"Delay Send 50 %: an echo half as loud; a CV on it at a half: a quarter, at 0: none ({share})")
    check(rv_reset.get("active") is False and rv_reset.get("send_v1") == 0, f"Reset turns it off ({rv_reset})")


@phase("66")
def delay_glide_phase(sim):
    print("== 66: the Delay's Time turned or moved by a CV: the echoes go there as on a tape, an octave up or down on the way")
    img = card_image(sim, "66")
    r = Run(sim, img, "66-delay-glide")
    r.do("wait:2500 idle")
    web("PUT", "/drop_sample", tone_raw(440, 0.3), {"Name": "ci_dly"})
    web("POST", "/api/slots?slot=1&kind=user&name=ci_dly")
    r.do("tab:preset idle press idle fwd:4 idle press idle fwd:1 press idle wait:800 long idle long idle")     # Reset
    r.do("tab:play idle press idle fwd:5 press fwd:100 press idle long idle long idle long idle")   # V1's Delay Send 100 %

    def echo(meanwhile="wait:500"):
        """a note of 0.3 s; 0.5 s after its end, meanwhile: when its first echo starts (ms), how long it is, its Hz"""
        res = r.do(f"rec:2600 gate:1=300 wait:500 {meanwhile} audio")
        rows = res.audio[0][2] if res and res.audio else []
        on = [k for k, x in enumerate(rows) if k >= 9 and x[1] > 500]
        end = next((k for k in on if k + 1 not in on), 0) if on else 0
        part = rows[on[0]:end + 1] if on else []
        return (on[0] * 50, len(part) * 50, pitch(part[1:-1])) if on else (0, 0, 0)
    r.do("tab:play idle fwd:2 press idle press idle press fwd:1 press idle fwd:2 press fwd:500 idle")   # on; Time 1250, still held
    still = echo()
    up = echo("bwd:250")                                        # to 750 ms
    there = echo()
    r.do("press idle long idle long idle long idle")
    matrix_set(r, 4, "Delay", "Delay Time", 50)
    r.do("cv:4=2048 wait:1500")                                 # (0 V: a jack for +-5 V)
    down = echo("cv:4=4095")                                    # to 1500 ms
    r.do("wait:2500")
    far = echo()
    matrix_set(r, 4, "None")
    r.do("cv:4=off wait:2500")
    back = echo()
    r.finish()
    near = lambda e, ms, long, hz: abs(e[0] - ms) <= 60 and abs(e[1] - long) <= 60 and abs(e[2] - hz) <= 0.06 * hz
    check(near(still, 1250, 300, 440), f"Time 1250 ms: the echo then, as long and as high as the note ({still})")
    check(700 <= up[0] <= 1100 and up[1] <= 220 and abs(up[2] - 880) <= 60,
          f"turned to 750 ms before it came: it comes sooner, half as long, an octave higher ({up})")
    check(near(there, 750, 300, 440), f"there: as the note again, after 750 ms ({there})")
    check(abs(down[0] - 750) <= 60 and 480 <= down[1] <= 620 and abs(down[2] - 220) <= 25,
          f"a CV to 1500 ms, the echo's first 50 ms over: the rest twice as long, an octave lower ({down})")
    check(near(far, 1500, 300, 440), f"there: after 1500 ms ({far})")
    check(near(back, 750, 300, 440), f"the CV taken off: back at the page's Time ({back})")


@phase("36")
def filter_phase(sim):
    print("== 36: the filter: Low-pass, High-pass (12/24 dB), Band-pass, Notch, Morph; Track, V/oct, "
          "Resonance up to singing; presets")
    img = card_image(sim, "36")
    r = Run(sim, img, "36-filter")
    r.do("wait:2500 idle")
    web("PUT", "/drop_sample", tone_raw(2000, 12), {"Name": "ci_flt"})
    web("POST", "/api/slots?slot=1&kind=user&name=ci_flt")
    RESET = "tab:preset idle press idle fwd:4 idle press idle fwd:1 press idle wait:800 long idle long idle"
    r.do(RESET)
    FILT = "tab:play idle press idle fwd:10 press idle"         # Voice 1 > Filter, row 0
    BACK = "long idle long idle long idle"

    def level():
        """the 2 kHz tone's level (median RMS of the louder channel) and zero crossings a second"""
        res = r.do("gate:1=off wait:100 gate:1=on wait:250 rec:500 audio")
        rows = [a[2] for a in res.audio][0] if res and res.audio else []
        if not rows:
            return 0, 0
        return sorted(max(x[1], x[2]) for x in rows)[len(rows) // 2], sorted(x[4] for x in rows)[len(rows) // 2]

    def flt():
        res = r.do("state")
        vs = (res.states[-1] if res and res.states else {}).get("voice_settings") or [{}]
        return vs[0].get("filter") or {}

    db = lambda a, b: 20 * math.log10(a / b) if a > 0 and b > 0 else -99.0
    ref = level()[0]
    r.do(f"{FILT} press fwd:1 press idle fwd:2 press bwd:52 press idle {BACK}")     # on; Cutoff 500 Hz
    f_lp = flt()
    lp12 = level()[0]
    r.do(f"{FILT} fwd:4 press fwd:1 press idle {BACK}")                          # Slope 24 dB
    lp24 = level()[0]
    r.do(f"{FILT} fwd:1 press fwd:1 press idle {BACK}")                          # High-pass (24 dB)
    hp24 = level()[0]
    r.do(f"{FILT} fwd:1 press fwd:1 press idle fwd:1 press fwd:104 press idle {BACK}")   # Band-pass, 2 kHz
    bp = level()[0]
    r.do(f"{FILT} fwd:1 press fwd:1 press idle {BACK}")                          # Notch
    notch = level()[0]
    r.do(f"{FILT} fwd:1 press fwd:1 press idle fwd:1 press bwd:104 press idle {BACK}")   # Morph, 500 Hz
    m0 = level()[0]
    r.do(f"{FILT} fwd:4 press fwd:100 press idle {BACK}")                        # Morph 100 %: High-pass
    m100 = level()[0]
    r.do("gate:1=on wait:300")
    live0 = flt().get("live_hz", 0)
    matrix_set(r, 4, "Voice 1", "V1 Flt V/oct", 100)
    r.do("cv:4=2458 wait:300")                          # +1 V on CV 4 (410 counts a volt)
    live1 = flt().get("live_hz", 0)
    r.do(f"cv:4=2048 {FILT} fwd:5 press fwd:100 press idle {BACK}")             # Track 100 %
    r.do("tab:play idle press idle fwd:2 press fwd:12 press idle long idle long idle long idle")  # Pitch +12
    r.do("gate:1=on wait:300")
    live2 = flt().get("live_hz", 0)
    # Low-pass (Morph round to it), Resonance from CV 5 (100 %, at its top): it sings at the cutoff
    r.do(f"{FILT} fwd:1 press fwd:1 press idle {BACK}")
    matrix_set(r, 5, "Voice 1", "V1 Resonance", 100)
    r.do("cv:5=4095 wait:1500")
    live3 = flt().get("live_hz", 0)
    sing, sing_zc = level()
    r.do("gate:1=off cv:4=off cv:5=off")
    r.finish()
    check(f_lp.get("active") is True and f_lp.get("type") == 0 and f_lp.get("cutoff") == 242,
          f"the Filter page: on, Low-pass, Cutoff 500 Hz ({f_lp})")
    check(-30 < db(lp12, ref) < -20, f"Low-pass 12 dB at 500 Hz: the 2 kHz tone at {db(lp12, ref):+.1f} dB (-24 expected)")
    check(-56 < db(lp24, ref) < -40, f"24 dB: {db(lp24, ref):+.1f} dB (-48 expected)")
    check(-2 < db(hp24, ref) < 2, f"High-pass at 500 Hz: {db(hp24, ref):+.1f} dB (0 expected)")
    check(-2 < db(bp, ref) < 2, f"Band-pass around 2 kHz: {db(bp, ref):+.1f} dB (0 expected)")
    check(db(notch, ref) < -30, f"Notch at 2 kHz: {db(notch, ref):+.1f} dB (deep expected)")
    check(-30 < db(m0, ref) < -20 and -2 < db(m100, ref) < 2,
          f"Morph at 500 Hz: Low-pass {db(m0, ref):+.1f} dB, High-pass {db(m100, ref):+.1f} dB")
    check(480 < live0 < 520 and 950 < live1 < 1050, f"V/oct: +1 V on CV 4 doubles the cutoff ({live0} -> {live1} Hz)")
    check(950 < live2 < 1050, f"Track 100 %: the voice an octave up (Pitch +12), the cutoff too ({live2} Hz, 0 V on CV 4)")
    check(sing > 1000 and abs(sing_zc - live3) < 0.1 * live3,
          f"Resonance at its top (from CV 5) sings at the cutoff ({sing_zc} crossings/s at {live3} Hz, level {sing})")


def card_folder(d):
    """what every phase's card has: ci-card/, plus a RAW of 578526 as decoded before conversion
    existed: 48 kHz data (a 1 kHz sine at 48 kHz, which plays at 918.75 Hz), its JSN without
    "raw_rate". 610124 has no RAW: its slot must play silence."""
    shutil.rmtree(d, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "ci-card"), d, ignore=shutil.ignore_patterns("README.md"))
    os.makedirs(os.path.join(d, "RAW"))
    n_old = mp3_frames(os.path.join(d, "POOL", "578526.MP3"))[0] * 1152
    with open(os.path.join(d, "RAW", "578526.RAW"), "wb") as f:
        f.write(b"".join(struct.pack("<hh", v, v) for v in
                         (int(8000 * math.sin(2 * math.pi * 1000 * i / 48000)) for i in range(n_old))))
    return d


def base_card(sim):
    """the image every phase's card is a copy of, made once"""
    img = os.path.join(OUT, "base.img")
    compare.make_card(sim, card_folder(os.path.join(OUT, "card")), img)
    return img


def card_image(sim, nr, sounds=None, slot1=None):
    """phase nr's own card. sounds: {name: (its RAW's bytes, its slices or None)}, in USR as if recorded;
    slot1: the one of them in slot 1"""
    global BASE
    img = os.path.join(OUT, f"{nr}.img")
    if not sounds:
        BASE = BASE or base_card(sim)
        subprocess.run(["cp", "--sparse=always", BASE, img], check=True)
        return img
    d = card_folder(os.path.join(OUT, f"card-{nr}-in"))
    os.makedirs(os.path.join(d, "USR"))
    for name, (raw, slices) in sounds.items():
        with open(os.path.join(d, "USR", name + ".RAW"), "wb") as f:
            f.write(raw)
        jsn = {"name": name, "id": name, "description": "from ci_test.py", "tags_s": "recording",
               "username": "myself", "url": "recorded", "license": "own license", "frames": len(raw) // 4}
        if slices:
            jsn["edit"] = {"start": 0, "end": len(raw) // 4, "slices": slices}
        with open(os.path.join(d, "USR", name + ".JSN"), "w") as f:
            json.dump(jsn, f)
    if slot1:
        path = os.path.join(d, "CONFIG.JSN")
        cfg = json.load(open(path))
        cfg["slots"][0] = {"name": slot1, "file": f"/USR/{slot1}.RAW"}
        with open(path, "w") as f:
            json.dump(cfg, f)
    compare.make_card(sim, d, img)
    return img


@phase("67")
def small_card_phase(sim):
    """A card smaller than its file system (a larger one's image copied onto it): the page's status line says so."""
    print("== 67: a card smaller than its file system")
    img = card_image(sim, "67")
    whole = os.path.getsize(img)
    for cut in (0, 64 << 20):
        os.truncate(img, whole - cut)
        r = Run(sim, img, f"67-card-{'small' if cut else 'whole'}")
        r.do("wait:2500 idle")
        code, j = web_json("GET", "/api/info")
        want = whole - cut if cut else None
        check(code == 200 and j and j.get("card_size", 0) > 0 and j.get("card_real") == want,
              f"/api/info, {cut >> 20} MB missing: card_real {want} ({code} {j})")
        r.finish()


def main():
    global OUT, HTTP_PORT, FAKE, BASE
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sim-binary", default=os.path.join(HERE, "..", "..", "sim", "build", "straempler-sim"))
    ap.add_argument("--out", default="ci-out", help="output directory: logs, card images (default ci-out)")
    ap.add_argument("--phases", help="only these, e.g. 29,36 (default: all, in the order of the file)")
    ap.add_argument("--base", help="the base card's image, if it is there already (ci_par.py)")
    a = ap.parse_args()
    wanted = a.phases.split(",") if a.phases else list(PHASES)
    unknown = [p for p in wanted if p not in PHASES]
    if unknown:
        sys.exit(f"no phase {', '.join(unknown)}; there are {', '.join(PHASES)}")
    OUT, sim, BASE = a.out, os.path.abspath(a.sim_binary), a.base
    os.makedirs(OUT, exist_ok=True)
    HTTP_PORT = free_port()
    FAKE = FakeFreesound(os.path.join(HERE, "ci-card", "POOL", "578526.MP3"))
    for p in wanted:
        try:
            PHASES[p](sim)
        except Exception:                   # (a command without an answer, mostly: what was the simulator doing?)
            r = Run.last_one
            if r and r.t.p.poll() is None:
                r.t.p.kill()
            if r and not r.t.p.stdout.closed:
                r.log += r.t.p.stdout.read().splitlines()
            if r:
                with open(os.path.join(OUT, r.name + ".log"), "w") as f:
                    f.write("\n".join(r.log) + "\n")
                failed = [x.cmd for x in r.results if not x.ok]
                print(f"broke off in {r.name}, exit code {r.t.p.wait()}, after: {failed}\n  " + "\n  ".join(r.log[-25:]), flush=True)
            raise
    print(f"\n{len(failures)} check(s) failed" if failures else "\nall checks passed")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
