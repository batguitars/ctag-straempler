#!/usr/bin/env python3
"""Runs harness commands on the real firmware binary in Espressif's QEMU, counting instructions.

With -icount every instruction takes 4 ns, so a benchmark gives the same figure each time, to
compare before and after a change. The module takes about 2 to 2.5 times as long (the flash
cache and PSRAM's waits, and what an instruction really takes, are not in it).

  qemu_bench.py [--build build-qemu] [--sd card.img] [--out log.txt] [--timeout 60] CMD...

  qemu_bench.py wormbench:400,100              all 64 modes of the WORM at normal speed
  qemu_bench.py macroosc:400                   the 24 Plaits models
  qemu_bench.py --sd card.img "gate:1=on gate:2=on wait:4000 blocktime:6000"
                                               the audio task's parts, with the card's preset

The build: see qemu_boot_test.py. Needs qemu-system-xtensa and esptool.py on PATH (ESP-IDF's
export.sh), and a card image (default: the one qemu_boot_test.py leaves in qemu-out).
QEMU knows no recip0.s: the distortion divides there, its figure is about half too high.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default="build-qemu")
    ap.add_argument("--sd", default="qemu-out/card.img")
    ap.add_argument("--out")
    ap.add_argument("--timeout", type=float, default=60)
    ap.add_argument("commands", nargs="+")
    a = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        flash, card = os.path.join(tmp, "flash.bin"), os.path.join(tmp, "card.img")
        subprocess.run(["esptool.py", "--chip", "esp32", "merge_bin", "--fill-flash-size", "16MB", "-o", flash,
                        "@flash_args"], cwd=a.build, check=True, stdout=subprocess.DEVNULL)
        shutil.copy(a.sd, card)
        q = subprocess.Popen(["qemu-system-xtensa", "-nographic", "-machine", "esp32", "-m", "4M",
                              "-icount", "shift=2,sleep=off", "-drive", f"file={flash},if=mtd,format=raw",
                              "-drive", f"file={card},if=sd,format=raw", "-nic", "none", "-serial", "stdio",
                              "-monitor", "none"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        timer = threading.Timer(a.timeout, q.kill)
        timer.start()
        log = open(a.out, "w") if a.out else None
        todo, crashed = list(a.commands), False
        left = len(todo) + 1                    # "ready", then a "done" for each command line
        try:
            for raw in q.stdout:
                line = re.sub(r"\x1b\[[0-9;]*m", "", raw.decode(errors="replace")).rstrip()
                if log:
                    log.write(line + "\n")
                if re.search(r"Guru Meditation|abort\(\) was called|assert failed", line):
                    print(line)
                    crashed = True
                    break
                if not line.startswith("TH> "):
                    continue
                if line not in ("TH> ready", "TH> done"):
                    print(line[4:], flush=True)
                    continue
                left -= 1
                if not left:
                    break
                time.sleep(0.5)
                q.stdin.write((todo.pop(0) + "\n").encode())
                q.stdin.flush()
        finally:
            timer.cancel()
            q.kill()
            q.wait()
            if log:
                log.close()
    if left or crashed:
        print("qemu_bench: " + ("it crashed" if crashed else "no answer in time"), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
