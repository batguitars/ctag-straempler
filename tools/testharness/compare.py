#!/usr/bin/env python3
"""Run the same test harness command lines on the module and in the simulator, and
compare what comes back: screenshots, audio summaries, state and replies.

  compare.py --port /dev/ttyUSB0 --card ~/card-copy --out cmp \\
      "fwd:1 long idle shot:slot.png state" "rec:2000 gate:1=500 audio:gate.csv"

Both sides should start from the same place:
- --card DIR: a copy of the module's SD card (presets, slot samples, CONFIG.JSN). The
  simulator gets a fresh card image with its contents (OUT/card.img).
- The module is rebooted first (--no-reboot: not), so both start at the main screen.

OUT gets module/ and sim/ with the screenshots and audio CSVs, diff-*.png for screens that
differ (the simulator's screen dimmed, differing pixels red) and report.md. The exit code
is 0 when nothing differs beyond what is ignored.

What is ignored or tolerated:
- screens: the clock (top right); --ignore X,Y,W,H for more regions
- audio: the windows start at the first sound on each side (the harness finds it to the
  sample); its time may differ by --onset-tol ms (default 60); levels may differ by --audio-tol
  (default 15 %, at least 100), pitch by 10 % where both sides are louder than 300
- state: "info" (heap, uptime) and "wifi" (connecting takes the module a while;
  --strict-state compares wifi too)
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import th  # noqa: E402

CLOCK = (240, 0, 80, 20)


# ------------------------------------------------------------------ screens

def compare_screens(a, b, ignore):
    """a, b: th.Shot. Returns (differing pixels, bounding box or None, mask of differences)."""
    if (a.w, a.h) != (b.w, b.h):
        return -1, None, None
    w, h = a.w, a.h
    skip = bytearray(w * h)
    for x0, y0, rw, rh in ignore:
        for y in range(max(0, y0), min(h, y0 + rh)):
            skip[y * w + max(0, x0):y * w + min(w, x0 + rw)] = b"\1" * (min(w, x0 + rw) - max(0, x0))
    diff = bytearray(w * h)
    n, box = 0, None
    pa, pb = a.rgb, b.rgb
    for y in range(h):
        ra, rb = pa[y * w * 3:(y + 1) * w * 3], pb[y * w * 3:(y + 1) * w * 3]
        if ra == rb:
            continue
        for x in range(w):
            i = y * w + x
            if not skip[i] and ra[x * 3:x * 3 + 3] != rb[x * 3:x * 3 + 3]:
                diff[i] = 1
                n += 1
                box = (min(box[0], x), min(box[1], y), max(box[2], x), max(box[3], y)) if box else (x, y, x, y)
    return n, box, diff


def write_diff_png(path, sim, diff):
    w, h = sim.w, sim.h
    out = bytearray(len(sim.rgb))
    for i in range(w * h):
        if diff[i]:
            out[i * 3:i * 3 + 3] = b"\xff\x20\x20"
        else:
            out[i * 3:i * 3 + 3] = bytes(v // 3 for v in sim.rgb[i * 3:i * 3 + 3])
    th.write_png(path, w, h, bytes(out))


# ------------------------------------------------------------------ audio

def onset(rows):
    return next((i for i, r in enumerate(rows) if r[3] > 0), None)


def compare_audio(ra, rb, tol):
    """rows of [ms, rms_l, rms_r, peak, hz_l, hz_r]. Returns (shift in windows, list of messages)."""
    oa, ob = onset(ra), onset(rb)
    if oa is None and ob is None:
        return 0, []
    if oa is None or ob is None:
        return 0, [f"sound only on the {'simulator' if oa is None else 'module'}"]
    shift = ob - oa   # the simulator's windows are shift later
    msgs = []
    for i, a in enumerate(ra):
        j = i + shift
        if j < 0 or j >= len(rb):
            continue
        b = rb[j]
        bad = []
        for k, name in ((1, "rms L"), (2, "rms R")):
            if abs(a[k] - b[k]) > max(tol * max(a[k], b[k]), 100):
                bad.append(f"{name} {a[k]} / {b[k]}")
        for k, lvl, name in ((4, 1, "Hz L"), (5, 2, "Hz R")):
            if a[lvl] > 300 and b[lvl] > 300 and abs(a[k] - b[k]) > max(0.1 * max(a[k], b[k]), 30):
                bad.append(f"{name} {a[k]} / {b[k]}")
        if bad:
            msgs.append(f"{a[0]} ms: " + ", ".join(bad))
    return shift, msgs


# ------------------------------------------------------------------ state

def compare_json(a, b, path=""):
    if isinstance(a, dict) and isinstance(b, dict):
        out = []
        for k in sorted(set(a) | set(b)):
            p = f"{path}.{k}" if path else k
            if k not in a or k not in b:
                out.append(f"{p}: {'missing on the module' if k not in a else 'missing in the simulator'}")
            else:
                out += compare_json(a[k], b[k], p)
        return out
    if isinstance(a, list) and isinstance(b, list):
        out = [f"{path}: {len(a)} / {len(b)} entries"] if len(a) != len(b) else []
        for i, (x, y) in enumerate(zip(a, b)):
            out += compare_json(x, y, f"{path}[{i}]")
        return out
    return [] if a == b else [f"{path}: {json.dumps(a)} / {json.dumps(b)}"]


# ------------------------------------------------------------------ running

def make_card(sim_binary, card_dir, image):
    """a fresh simulator card with card_dir's contents"""
    size = 0
    for root, _, files in os.walk(card_dir):
        size += sum(os.path.getsize(os.path.join(root, f)) for f in files)
    mb = max(256, int(size / 2**20 * 1.3) + 64)
    if os.path.exists(image):
        os.remove(image)
    subprocess.run([sim_binary, "--headless", "--mute", "--sd", image, "--sd-size", str(mb),
                    "--import", card_dir, "--script", "quit"],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=600, check=True)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="the module's serial port")
    ap.add_argument("--baud", type=int, default=115200)
    card = ap.add_mutually_exclusive_group()
    card.add_argument("--card", help="directory with a copy of the module's SD card")
    card.add_argument("--sd", help="simulator card image to use (copied to OUT first)")
    ap.add_argument("--sim-binary", default=os.path.join(here, "..", "..", "sim", "build", "straempler-sim"))
    ap.add_argument("--out", default="compare-out", help="output directory (default compare-out)")
    ap.add_argument("--no-reboot", action="store_true", help="do not reboot the module first")
    ap.add_argument("--ignore", action="append", default=[], metavar="X,Y,W,H",
                    help="screen region to ignore (repeatable); the clock is always ignored")
    ap.add_argument("--audio-tol", type=float, default=0.15)
    ap.add_argument("--onset-tol", type=int, default=60, help="ms the first sound may move")
    ap.add_argument("--strict-state", action="store_true", help="also compare state's wifi")
    ap.add_argument("--timeout", type=float, default=60)
    ap.add_argument("lines", nargs="+")
    a = ap.parse_args()

    ignore = [CLOCK] + [tuple(int(v) for v in s.split(",")) for s in a.ignore]
    os.makedirs(os.path.join(a.out, "module"), exist_ok=True)
    os.makedirs(os.path.join(a.out, "sim"), exist_ok=True)
    image = os.path.join(a.out, "card.img")
    if a.card:
        print(f"making the simulator's card from {a.card} ...", flush=True)
        make_card(a.sim_binary, a.card, image)
    elif a.sd:
        shutil.copyfile(a.sd, image)
    else:
        print("warning: no --card or --sd; the simulator starts with a blank card", file=sys.stderr)
        if os.path.exists(image):
            os.remove(image)

    mod = th.open_target(port=a.port, baud=a.baud)
    sim = None
    report, differences = [], 0
    try:
        if not a.no_reboot:
            print("rebooting the module ...", flush=True)
            r = th.run_line(mod, "reboot", [0], a.timeout, save=False)
            if not r.ok:
                sys.exit(f"module: {r.replies[-1] if r.replies else 'no answer'}")
        sim = th.open_target(sim_binary=a.sim_binary, sim_args=["--mute", "--sd", image], timeout=a.timeout)
        # let both finish starting up (the module's UI draws for a while after "ready")
        th.run_line(mod, "wait:2000 idle", [0], a.timeout, save=False)
        th.run_line(sim, "wait:2000 idle", [0], a.timeout, save=False)

        counters = {"module": [0], "sim": [0]}
        for n, cmd in enumerate(a.lines, 1):
            res = {}

            def go(name, t):
                res[name] = th.run_line(t, cmd, counters[name], a.timeout, save=False)
            threads = [threading.Thread(target=go, args=("module", mod)), threading.Thread(target=go, args=("sim", sim))]
            for t in threads:
                t.start()
            for t in threads:
                t.join()
            rm, rs = res["module"], res["sim"]
            lines = []
            for side, r in (("module", rm), ("simulator", rs)):
                if not r.ok:
                    lines.append(f"- {side}: " + "; ".join(x for x in r.replies if x.startswith(("err", "timeout"))))

            for (pm, sm), (_, ss) in zip(rm.shots, rs.shots):
                name = os.path.basename(pm)
                th.write_png(os.path.join(a.out, "module", name), sm.w, sm.h, sm.rgb)
                th.write_png(os.path.join(a.out, "sim", name), ss.w, ss.h, ss.rgb)
                npx, box, diff = compare_screens(sm, ss, ignore)
                if npx == 0:
                    lines.append(f"- screen `{name}`: same")
                elif npx < 0:
                    lines.append(f"- screen `{name}`: sizes differ ({sm.w}x{sm.h} / {ss.w}x{ss.h})")
                else:
                    dname = "diff-" + name
                    write_diff_png(os.path.join(a.out, dname), ss, diff)
                    lines.append(f"- screen `{name}`: **{npx} pixels differ** in x {box[0]}-{box[2]}, "
                                 f"y {box[1]}-{box[3]} (`{dname}`)")
            if len(rm.shots) != len(rs.shots):
                lines.append(f"- screens: {len(rm.shots)} from the module, {len(rs.shots)} from the simulator")

            for i, ((pm, fm, am), (_, fs, as_)) in enumerate(zip(rm.audio, rs.audio)):
                name = os.path.basename(pm) if pm else f"audio-{n}-{i + 1}.csv"
                for side, rows in (("module", am), ("sim", as_)):
                    with open(os.path.join(a.out, side, name), "w") as f:
                        f.write("ms,rms_l,rms_r,peak,hz_l,hz_r\n")
                        f.writelines(",".join(map(str, row)) + "\n" for row in rows)
                shift, msgs = compare_audio(am, as_, a.audio_tol)
                when = f", simulator {shift * 50:+d} ms" if shift else ""
                if am and as_ and am[0][3] > 0 and as_[0][3] > 0:
                    d_on = as_[0][0] - am[0][0]
                    when += f", onset {am[0][0]} / {as_[0][0]} ms"
                    if abs(d_on) > a.onset_tol:
                        msgs.insert(0, f"onset {am[0][0]} / {as_[0][0]} ms (more than {a.onset_tol} ms apart)")
                if msgs:
                    lines.append(f"- audio `{name}`: **{len(msgs)} windows differ**{when} (module / simulator)")
                    lines += [f"  - {m}" for m in msgs[:12]] + (["  - ..."] if len(msgs) > 12 else [])
                else:
                    loud = sum(1 for r in am if r[3] > 0)
                    lines.append(f"- audio `{name}`: same within tolerance (sound in {loud} windows{when})")

            for sm, ss in zip(rm.states, rs.states):
                sm, ss = dict(sm), dict(ss)
                for k in ("info",) if a.strict_state else ("info", "wifi"):
                    sm.pop(k, None)
                    ss.pop(k, None)
                d = compare_json(sm, ss)
                lines.append("- state: same" if not d else "- state: **differs** (module / simulator)")
                lines += [f"  - {x}" for x in d]

            other = lambda r: [x for x in r.replies if not x.startswith(("state ", "shot ", "err", "timeout"))]
            if other(rm) != other(rs):
                lines.append(f"- replies differ: module {other(rm)}, simulator {other(rs)}")

            bad = sum(1 for x in lines if "**" in x or x.startswith(("- module", "- simulator", "- replies", "- screens:")))
            differences += bad
            head = f"### {n}. `{cmd}`" + ("" if bad else " — same")
            report += [head, ""] + lines + [""]
            print(head.replace("### ", "").replace("`", ""), flush=True)
            for x in lines:
                print("   " + x.replace("**", "").replace("`", ""), flush=True)
    finally:
        mod.close()
        if sim:
            sim.close()

    with open(os.path.join(a.out, "report.md"), "w") as f:
        f.write(f"# Module vs simulator, {time.strftime('%Y-%m-%d %H:%M')}\n\n")
        f.write(f"{differences} difference(s). Ignored: clock" + (f", regions {a.ignore}" if a.ignore else "")
                + ", state.info" + ("" if a.strict_state else ", state.wifi") + ".\n\n")
        f.write("\n".join(report))
    print(f"\n{differences} difference(s); report: {os.path.join(a.out, 'report.md')}")
    sys.exit(0 if differences == 0 else 1)


if __name__ == "__main__":
    main()
