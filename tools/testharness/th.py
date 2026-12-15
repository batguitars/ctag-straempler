#!/usr/bin/env python3
"""Drive the Strämpler's test harness: on the module over the serial console, or in the
desktop simulator. Each argument is one command line; the tool sends it, prints the
harness's replies and waits for "TH> done".

  th.py --port /dev/ttyUSB0 "state" "fwd:5 press press idle shot:settings.png"
  th.py --sim --sd card.img "wait:2500 state"

"shot:FILE.png" saves the display as FILE.png (a bare "shot": shot-N.png). "audio:FILE.csv"
saves the summary of a recording ("rec:MS" first) as FILE.csv (a bare "audio" prints it):
one row per 50 ms from the first sound, with RMS left/right, peak and rough pitch (zero
crossings). "reboot" must be
the last command on its line; the tool then waits until the harness is ready again.

Files on the card (paths from the card's root):
  "get:/PATH" saves the card's file here under its own name ("get:/PATH=LOCAL": as LOCAL).
  "put:/PATH" sends the file of that name from here to the card ("put:/PATH=LOCAL": the
  file LOCAL); it is checked (length, CRC) before it replaces /PATH. "rm:/PATH" deletes.
  Over the serial link a file moves at about 8 KB/s.

The module must run a test build (sdkconfig.test, see components/testharness). Opening the
port does not reset the module. Needs pyserial for --port (ESP-IDF's Python has it).
"""
import argparse
import base64
import os
import re
import struct
import subprocess
import sys
import time
import zlib

PREFIX = "TH> "


class Serial:
    def __init__(self, port, baud):
        import serial
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = port, baud, 0.2
        self.s.dtr = True  # set before opening: the auto-reset circuit then leaves the module running
        self.s.rts = True
        self.s.open()
        self.buf = b""
        self.s.reset_input_buffer()

    def send(self, line):
        self.s.write(line.encode() + b"\n")

    def readline(self, deadline):
        while b"\n" not in self.buf:
            if time.time() > deadline:
                return None
            # what has arrived, or wait for one byte: a fixed size would wait out the
            # timeout on every short reply (0.2 s per line)
            self.buf += self.s.read(self.s.in_waiting or 1)
        line, self.buf = self.buf.split(b"\n", 1)
        return line.decode(errors="replace").rstrip("\r")

    def close(self):
        self.s.close()


class Sim:
    def __init__(self, binary, args):
        self.p = subprocess.Popen([binary, "--headless", "--stdin"] + args, stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)

    def send(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()

    def readline(self, deadline):
        line = self.p.stdout.readline()  # the simulator answers or exits; the timeout is for the module
        return None if line == "" else line.rstrip("\n")

    def close(self):
        self.p.stdin.close()
        self.p.wait(timeout=10)


def write_png(path, w, h, rgb):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


class Shot:
    """collects a "TH> shot" stream (components/testharness/th_fb.c) and decodes it"""

    def __init__(self, header):
        _, w, h = header.split()
        self.w, self.h, self.data = int(w), int(h), bytearray()

    def add(self, b64):
        self.data += base64.b64decode(b64)

    def finish(self, trailer, path):
        _, n, crc = trailer.split()
        if int(n) != len(self.data) or int(crc, 16) != zlib.crc32(self.data):
            raise ValueError(f"screenshot damaged in transfer ({len(self.data)} of {n} bytes)")
        rgb = bytearray()
        for i in range(0, len(self.data), 4):
            rgb += bytes(self.data[i + 1:i + 4]) * self.data[i]
        if len(rgb) != self.w * self.h * 3:
            raise ValueError(f"screenshot has {len(rgb) // 3} pixels, expected {self.w * self.h}")
        self.rgb = bytes(rgb)
        if path:
            write_png(path, self.w, self.h, self.rgb)
        return len(self.data)


def shot_names(cmd, counter):
    """the file names of the shot commands in a line, in order"""
    names = []
    for tok in cmd.split():
        name, _, val = tok.partition(":")
        if name == "shot":
            counter[0] += 1
            names.append(val or f"shot-{counter[0]}.png")
    return names


def get_names(cmd):
    """the local file names of the get commands in a line, in order"""
    names = []
    for tok in cmd.split():
        name, _, val = tok.partition(":")
        if name == "get":
            path, _, local = val.partition("=")
            names.append(local or os.path.basename(path))
    return names


PUT_CHUNK = 288     # bytes per putdata line (384 base64 characters)


def expand_puts(cmd):
    """the command line as the lines to send: each put:/PATH[=LOCAL] becomes the transfer
    (put:/PATH=<bytes>:<crc32>, putdata lines, putend), the other commands stay in order"""
    lines, cur = [], []
    for tok in cmd.split():
        name, _, val = tok.partition(":")
        if name != "put" or re.search(r"=\d+:[0-9a-fA-F]+$", val):   # already a transfer's first line
            cur.append(tok)
            continue
        path, _, local = val.partition("=")
        data = open(local or os.path.basename(path), "rb").read()
        if cur:
            lines.append(" ".join(cur))
            cur = []
        lines.append(f"put:{path}={len(data)}:{zlib.crc32(data):08x}")
        lines += ["putdata:" + base64.b64encode(data[i:i + PUT_CHUNK]).decode()
                  for i in range(0, len(data), PUT_CHUNK)]
        lines.append("putend")
    if cur:
        lines.append(" ".join(cur))
    return lines


def audio_names(cmd):
    """the file names of the audio commands in a line, in order (None: print it)"""
    return [tok.partition(":")[2] or None for tok in cmd.split() if tok.partition(":")[0] == "audio"]


def open_target(port=None, baud=115200, sim_binary=None, sim_args=(), timeout=60):
    """the module (port) or a headless simulator, ready for commands"""
    if port:
        return Serial(port, baud)
    t = Sim(sim_binary, list(sim_args))
    deadline = time.time() + timeout
    said = []
    while (line := t.readline(deadline)) is not None:   # wait until the simulator listens
        if line == PREFIX + "ready":
            return t
        said.append(line)
    code = t.p.wait()
    raise RuntimeError(f"the simulator exited (code {code}) before it was ready:\n  "
                       + "\n  ".join(said[-5:]))


class Result:
    """what one command line brought back"""

    def __init__(self, cmd):
        self.cmd = cmd
        self.ok = True
        self.replies = []    # the harness's other replies, without "TH> "
        self.shots = []      # (path, Shot) in order
        self.audio = []      # (path or None, frames, rows): rows of [ms, rms_l, rms_r, peak, hz_l, hz_r]
        self.states = []     # parsed "state" replies
        self.files = []      # (local name, bytes) of the get commands


def run_line(t, cmd, counter, timeout=60, save=True, on_line=None):
    """sends one command line and collects the replies until "TH> done" (or "ready" after
    a reboot). save: write the shot, audio and get files named in the line. A line with a
    put is sent as several lines (expand_puts); their results come back as one."""
    if "put:" not in cmd:
        return _run_line(t, cmd, counter, timeout, save, on_line)
    try:
        parts = expand_puts(cmd)
    except OSError as e:
        r = Result(cmd)
        r.ok = False
        r.replies.append(f"err put: {e}")
        on_line and on_line(r.replies[-1])
        return r
    r = Result(cmd)
    for part in parts:
        sub = _run_line(t, part, counter, timeout, save, on_line)
        for k in ("replies", "shots", "audio", "states", "files"):
            getattr(r, k).extend(getattr(sub, k))
        if not sub.ok:
            r.ok = False
            break
    return r


def _run_line(t, cmd, counter, timeout=60, save=True, on_line=None):
    import json
    r = Result(cmd)
    t.send(cmd)
    names = shot_names(cmd, counter)
    anames = audio_names(cmd)
    gnames = get_names(cmd)
    getf = None
    rebooting = [t.partition(":")[0] for t in cmd.split()[-1:]] == ["reboot"]   # also reboot:nowifi
    end_marker = PREFIX + ("ready" if rebooting else "done")
    deadline = time.time() + timeout
    shot = audio = None
    resent = 0
    answered = False     # a reply to this line has come
    while True:
        line = t.readline(deadline)
        if line is None:
            r.replies.append(f"timeout: no '{end_marker[len(PREFIX):]}' (is it a test build?)")
            r.ok = False
            break
        if line == end_marker or line == PREFIX + "done":   # "done": the reboot failed
            break
        if line == PREFIX + "ready" and resent < 2 and not answered:
            # the module (re)started after the line was sent and before any reply, e.g. just
            # after a flash's reset: its harness was not listening yet and the line is lost;
            # send it again. (After a reply it started during the line: a crash, reported.)
            resent += 1
            t.send(cmd)
            deadline = time.time() + timeout
            on_line and on_line("the module just started; the line sent again", log=True)
            continue
        if not line.startswith(PREFIX):
            if on_line:
                on_line(line, log=True)
            continue
        body = line[len(PREFIX):]
        if body == "ready":
            r.replies.append("the module restarted during the line")
            r.ok = False
            on_line and on_line(r.replies[-1])
            continue
        answered = True
        if body.startswith("shot "):
            shot = Shot(body)
        elif body.startswith("shotdata ") and shot:
            shot.add(body[9:])
        elif body.startswith("shotend ") and shot:
            path = names.pop(0) if names else f"shot-{counter[0]}.png"
            try:
                n = shot.finish(body, path if save else None)
                r.shots.append((path, shot))
                msg = f"saved {path} ({shot.w}x{shot.h}, {n} bytes)" if save else f"shot {path}"
            except ValueError as e:
                msg, r.ok = f"err {path}: {e}", False
            r.replies.append(msg)
            on_line and on_line(msg)
            shot = None
        elif body.startswith("file "):
            getf = bytearray()
        elif body.startswith("filedata ") and getf is not None:
            getf += base64.b64decode(body[9:])
        elif body.startswith("fileend ") and getf is not None:
            _, n, crc = body.split()
            path = gnames.pop(0) if gnames else "get.bin"
            if int(n) != len(getf) or int(crc, 16) != zlib.crc32(getf):
                msg, r.ok = f"err {path}: damaged in transfer ({len(getf)} of {n} bytes)", False
            else:
                r.files.append((path, bytes(getf)))
                if save:
                    with open(path, "wb") as f:
                        f.write(getf)
                msg = f"saved {path} ({len(getf)} bytes)" if save else f"got {path} ({len(getf)} bytes)"
            r.replies.append(msg)
            on_line and on_line(msg)
            getf = None
        elif body.startswith("audio "):
            audio = [anames.pop(0) if anames else None, int(body.split()[1]), []]
            if not audio[0]:
                on_line and on_line(body)
        elif body.startswith("audiowin ") and audio:
            audio[2].append([int(v) for v in body[9:].split()])
            if not audio[0]:
                on_line and on_line(body)
        elif body == "audioend" and audio:
            path, frames, rows = audio
            r.audio.append(tuple(audio))
            if path and save:
                with open(path, "w") as f:
                    f.write("ms,rms_l,rms_r,peak,hz_l,hz_r\n")
                    f.writelines(",".join(map(str, row)) + "\n" for row in rows)
                msg = (f"saved {path} ({frames * 1000 // 44100} ms, {len(rows)} windows from "
                       f"{rows[0][0] if rows else 0} ms, sound in {sum(1 for row in rows if row[3] > 0)})")
                r.replies.append(msg)
                on_line and on_line(msg)
            elif not path:
                on_line and on_line(body)
            audio = None
        else:
            if body.startswith("err"):
                r.ok = False
            if body.startswith("state "):
                try:
                    r.states.append(json.loads(body[6:]))
                except ValueError:
                    pass
            r.replies.append(body)
            on_line and on_line(body)
    return r


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    target = ap.add_mutually_exclusive_group(required=True)
    target.add_argument("--port", help="the module's serial port, e.g. /dev/ttyUSB0")
    target.add_argument("--sim", action="store_true", help="run the simulator (headless)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--sim-binary", default=os.path.join(here, "..", "..", "sim", "build", "straempler-sim"))
    ap.add_argument("--sd", help="simulator: SD card image")
    ap.add_argument("--audio-in", help="simulator: WAV file fed into the audio input (External In)")
    ap.add_argument("--loopback", action="store_true", help="simulator: the outputs patched into the inputs")
    ap.add_argument("--no-wifi", action="store_true", help="simulator: a module not connected to WiFi")
    ap.add_argument("--log", action="store_true", help="also print the firmware's log lines")
    ap.add_argument("--timeout", type=float, default=60, help="seconds to wait for each line (default 60)")
    ap.add_argument("lines", nargs="+", help="command lines, e.g. \"fwd:2 press state\"")
    a = ap.parse_args()

    def show(line, log=False):
        if not log:
            print(line, flush=True)
        elif a.log:
            print("| " + line, flush=True)

    sim_args = ((["--sd", a.sd] if a.sd else []) + (["--audio-in", a.audio_in] if a.audio_in else [])
                + (["--loopback"] if a.loopback else []) + (["--no-wifi"] if a.no_wifi else []))
    t = open_target(a.port, a.baud, a.sim_binary, sim_args, a.timeout)
    ok = True
    try:
        counter = [0]
        for cmd in a.lines:
            r = run_line(t, cmd, counter, a.timeout, on_line=show)
            if not r.ok:
                if r.replies and r.replies[-1].startswith("timeout"):
                    print(f"{r.replies[-1]} for '{cmd}'", file=sys.stderr)
                ok = False
                break
    finally:
        t.close()
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
