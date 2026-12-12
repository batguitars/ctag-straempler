#!/usr/bin/env python3
"""Drive the Strämpler's test harness: on the module over the serial console, or in the
desktop simulator. Each argument is one command line; the tool sends it, prints the
harness's replies and waits for "TH> done".

  th.py --port /dev/ttyUSB0 "state" "fwd:4 long press state"
  th.py --sim --sd card.img "wait:2500 state"

The module must run a test build (sdkconfig.test, see components/testharness). Opening the
port does not reset the module. Needs pyserial for --port (ESP-IDF's Python has it).
"""
import argparse
import os
import subprocess
import sys
import time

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
        for cmd in a.lines:
            t.send(cmd)
            deadline = time.time() + a.timeout
            while True:
                line = t.readline(deadline)
                if line is None:
                    print(f"timeout: no 'done' for '{cmd}' (is it a test build?)", file=sys.stderr)
                    ok = False
                    break
                if line == PREFIX + "done":
                    break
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
