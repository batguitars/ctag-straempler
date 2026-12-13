#!/usr/bin/env python3
"""Boot test of the real firmware binary in Espressif's QEMU (ESP32), for CI.

The firmware is built with sdkconfig.qemu (QEMU has no audio PLL and no WiFi radio; see
CONFIG_STRAEMPLER_QEMU) and sdkconfig.test (the test harness on the serial console):

  idf.py -B build-qemu -D SDKCONFIG=build-qemu/sdkconfig \\
         -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.test;sdkconfig.qemu" build

The test boots it with an SD card image (by default one made from ci-card/ with the
simulator) and checks that:
  - the start-up runs through: SD card, audio task, menus, web server, test harness
  - nothing crashes: no panic, abort, failed assertion, watchdog or second reset
  - the harness answers: "ping", and "state" shows the main menu and the card's slots
Error lines are allowed only where the card makes them expected (its slots have no RAW
files: the voices play silence).

  qemu_boot_test.py [--build build-qemu] [--sd card.img | --sim-binary sim/build/straempler-sim]
                    [--out qemu-out] [--timeout 120]

Needs qemu-system-xtensa (ESP-IDF: idf_tools.py install qemu-xtensa) and esptool on PATH
(ESP-IDF's export.sh).
"""
import argparse
import json
import os
import queue
import re
import shutil
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

# start-up lines, in order (the firmware's log)
STARTUP = [
    "SD: Initializing SD card",
    "AUDIO: Starting audio task",
    "MENU: Screensaver",
    "WIFI: QEMU build: no WiFi radio",
    "REST-API: Starting server",
]
CRASH = re.compile(r"Guru Meditation|abort\(\) was called|assert failed|Backtrace:|stack overflow|"
                   r"Rebooting\.\.\.|Task watchdog got triggered|Interrupt wdt timeout|CORRUPT HEAP")
# error lines the CI card makes expected
EXPECTED_ERRORS = re.compile(r"AUDIO: Voice \d cannot play /RAW/")

failures = []


def check(cond, what):
    print(("ok    " if cond else "FAIL  ") + what, flush=True)
    if not cond:
        failures.append(what)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default="build-qemu", help="the firmware build directory (default build-qemu)")
    card = ap.add_mutually_exclusive_group()
    card.add_argument("--sd", help="SD card image (FAT, as the simulator makes them)")
    card.add_argument("--sim-binary", default=os.path.join(HERE, "..", "..", "sim", "build", "straempler-sim"),
                      help="simulator to make the card image from ci-card/ (when --sd is not given)")
    ap.add_argument("--out", default="qemu-out", help="output directory: flash and card images, log")
    ap.add_argument("--timeout", type=float, default=120, help="seconds for the whole start-up (default 120)")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)

    # flash image: bootloader, partition table and app at their offsets, padded to 16 MB
    flash = os.path.join(a.out, "flash.bin")
    subprocess.run(["esptool.py", "--chip", "esp32", "merge_bin", "--fill-flash-size", "16MB",
                    "-o", os.path.abspath(flash), "@flash_args"], cwd=a.build, check=True,
                   stdout=subprocess.DEVNULL)
    # card image: QEMU's SD card needs a power-of-two size
    img = os.path.join(a.out, "card.img")
    if a.sd:
        shutil.copyfile(a.sd, img)
    else:
        import compare
        compare.make_card(os.path.abspath(a.sim_binary), os.path.join(HERE, "ci-card"), img)
    size = os.path.getsize(img)
    p2 = 1 << (size - 1).bit_length()
    if p2 != size:
        with open(img, "r+b") as f:
            f.truncate(p2)

    qemu = subprocess.Popen(
        ["qemu-system-xtensa", "-nographic", "-machine", "esp32", "-m", "4M",
         "-drive", f"file={flash},if=mtd,format=raw", "-drive", f"file={img},if=sd,format=raw",
         "-nic", "none", "-serial", "stdio", "-monitor", "none"],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    lines = queue.Queue()

    def reader():
        for raw in qemu.stdout:
            lines.put(re.sub(r"\x1b\[[0-9;]*m", "", raw.decode(errors="replace")).rstrip("\r\n"))
        lines.put(None)
    threading.Thread(target=reader, daemon=True).start()

    log = []

    def wait_for(pred, deadline):
        """reads lines until pred(line) is true (the line) or the deadline (None)"""
        while True:
            try:
                line = lines.get(timeout=max(0.0, deadline - time.time()))
            except queue.Empty:
                return None
            if line is None:
                return None
            log.append(line)
            if pred(line):
                return line

    def send(cmd):
        qemu.stdin.write((cmd + "\n").encode())
        qemu.stdin.flush()

    t0 = time.time()
    deadline = t0 + a.timeout
    try:
        # the start-up, in order, then the harness's "ready"
        for step in STARTUP + ["TH> ready"]:
            line = wait_for(lambda l: step in l or CRASH.search(l), deadline)
            check(line is not None and step in line,
                  f"start-up: '{step}'" + (f" ({line})" if line and step not in line else
                                           f" after {time.time() - t0:.1f} s" if line else " (not seen)"))
            if line is None or step not in line:
                break
        if not failures:
            send("ping")
            line = wait_for(lambda l: l.startswith("TH> pong") or CRASH.search(l), time.time() + 20)
            check(line == "TH> pong", "harness answers ping")
            send("state")
            line = wait_for(lambda l: l.startswith("TH> state ") or CRASH.search(l), time.time() + 20)
            state = None
            if line and line.startswith("TH> state "):
                try:
                    state = json.loads(line[10:])
                except ValueError:
                    pass
            check(state is not None and state.get("menu_name") == "main", f"state: main menu ({state and state.get('menu_name')})")
            check(state is not None and state.get("wifi") is False,
                  "state: offline (the start-up did not wait for WiFi)")
            slots = [s.get("name") for s in (state or {}).get("slots", [])]
            check(slots == ["578526", "610124"], f"state: the card's slots {slots}")
            if state:
                print(f"      heap free {state['info']['heap_free']} bytes, "
                      f"minimum {state['info']['heap_min_free']}, up {state['info']['uptime_ms']} ms")
            # a few more seconds: anything that crashes soon after the start-up
            wait_for(lambda l: CRASH.search(l), time.time() + 10)
    finally:
        qemu.kill()
        qemu.wait()
        while True:      # the rest of the output
            try:
                line = lines.get(timeout=1)
            except queue.Empty:
                break
            if line is None:
                break
            log.append(line)
        with open(os.path.join(a.out, "qemu.log"), "w") as f:
            f.write("\n".join(log) + "\n")

    crashes = [l for l in log if CRASH.search(l)]
    check(not crashes, "no crash" + (f": {crashes[0]}" if crashes else ""))
    resets = [l for l in log if l.startswith("rst:")]
    check(len(resets) == 1, f"one reset (power-on), not {len(resets)}")
    errors = [l for l in log if re.match(r"E \(\d+\)", l) and not EXPECTED_ERRORS.search(l)]
    check(not errors, "no unexpected error lines" + (f": {errors[0]}" if errors else ""))

    print(f"\n{len(failures)} check(s) failed" if failures else "\nall checks passed")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
