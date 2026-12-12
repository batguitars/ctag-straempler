#!/usr/bin/env python3
"""Drive the Strämpler's test harness: on the module over the serial console, or in the
desktop simulator. Each argument is one command line; the tool sends it, prints the
harness's replies and waits for "TH> done".

  th.py --port /dev/ttyUSB0 "state" "fwd:4 long press idle shot:settings.png"
  th.py --sim --sd card.img "wait:2500 state"

"shot:FILE.png" saves the display as FILE.png (a bare "shot": shot-N.png). "audio:FILE.csv"
saves the summary of a recording ("rec:MS" first) as FILE.csv (a bare "audio" prints it):
one row per 50 ms with RMS left/right, peak and rough pitch (zero crossings). "reboot" must be
the last command on its line; the tool then waits until the harness is ready again.

The module must run a test build (sdkconfig.test, see components/testharness). Opening the
port does not reset the module. Needs pyserial for --port (ESP-IDF's Python has it).
"""
import argparse
import base64
import os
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
            self.buf += self.s.read(4096)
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
        write_png(path, self.w, self.h, bytes(rgb))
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


def audio_names(cmd):
    """the file names of the audio commands in a line, in order (None: print it)"""
    return [tok.partition(":")[2] or None for tok in cmd.split() if tok.partition(":")[0] == "audio"]


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    target = ap.add_mutually_exclusive_group(required=True)
    target.add_argument("--port", help="the module's serial port, e.g. /dev/ttyUSB0")
    target.add_argument("--sim", action="store_true", help="run the simulator (headless)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--sim-binary", default=os.path.join(here, "..", "..", "sim", "build", "straempler-sim"))
    ap.add_argument("--sd", help="simulator: SD card image")
    ap.add_argument("--log", action="store_true", help="also print the firmware's log lines")
    ap.add_argument("--timeout", type=float, default=60, help="seconds to wait for each line (default 60)")
    ap.add_argument("lines", nargs="+", help="command lines, e.g. \"fwd:2 long state\"")
    a = ap.parse_args()

    if a.port:
        t = Serial(a.port, a.baud)
    else:
        t = Sim(a.sim_binary, ["--sd", a.sd] if a.sd else [])

    def handle(line):
        if line.startswith(PREFIX):
            print(line[len(PREFIX):], flush=True)
        elif a.log:
            print("| " + line, flush=True)

    ok = True
    try:
        if a.sim:  # wait until the simulator is listening
            deadline = time.time() + a.timeout
            while (line := t.readline(deadline)) is not None:
                handle(line) if line != PREFIX + "ready" else None
                if line == PREFIX + "ready":
                    break
        counter = [0]
        for cmd in a.lines:
            t.send(cmd)
            names = shot_names(cmd, counter)
            anames = audio_names(cmd)
            audio = None   # rows of the audio summary being saved
            rebooting = cmd.split()[-1:] == ["reboot"] if cmd.split() else False
            end_marker = PREFIX + ("ready" if rebooting else "done")
            deadline = time.time() + a.timeout
            shot = None
            while True:
                line = t.readline(deadline)
                if line is None:
                    print(f"timeout: no '{end_marker[len(PREFIX):]}' for '{cmd}' (is it a test build?)",
                          file=sys.stderr)
                    ok = False
                    break
                if line == end_marker or line == PREFIX + "done":   # "done": the reboot failed
                    break
                if line.startswith(PREFIX + "shot "):
                    shot = Shot(line[len(PREFIX):])
                    continue
                if line.startswith(PREFIX + "shotdata ") and shot:
                    shot.add(line[len(PREFIX) + 9:])
                    continue
                if line.startswith(PREFIX + "shotend ") and shot:
                    path = names.pop(0) if names else f"shot-{counter[0]}.png"
                    try:
                        n = shot.finish(line[len(PREFIX):], path)
                        print(f"saved {path} ({shot.w}x{shot.h}, {n} bytes)", flush=True)
                    except ValueError as e:
                        print(f"err {path}: {e}", flush=True)
                        ok = False
                    shot = None
                    continue
                if line.startswith(PREFIX + "audio "):
                    path = anames.pop(0) if anames else None
                    if path:
                        audio = (path, line[len(PREFIX):].split()[1:], [])
                        continue
                if audio and line.startswith(PREFIX + "audiowin "):
                    audio[2].append(line[len(PREFIX) + 9:].split())
                    continue
                if audio and line == PREFIX + "audioend":
                    path, (frames, _), rows = audio
                    with open(path, "w") as f:
                        f.write("ms,rms_l,rms_r,peak,hz_l,hz_r\n")
                        f.writelines(",".join(r) + "\n" for r in rows)
                    loud = [r for r in rows if int(r[3]) > 0]
                    print(f"saved {path} ({int(frames) * 1000 // 44100} ms, {len(rows)} windows, "
                          f"sound in {len(loud)})", flush=True)
                    audio = None
                    continue
                if line.startswith(PREFIX + "err"):
                    ok = False
                handle(line)
            if not ok:
                break
    finally:
        t.close()
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
