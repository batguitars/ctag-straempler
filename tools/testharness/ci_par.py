#!/usr/bin/env python3
"""The simulator's CI: ci_test.py's phases, two at a time (--jobs), in less time than one after
the other. Each phase is a process with a card, a port and an output folder of its own.

    tools/testharness/ci_par.py [--sim-binary BIN] [--out ci-out] [--jobs 2]
    tools/testharness/ci_par.py --phases 29,36      only these

A phase that did not run to its end fails the CI. The card images of a phase that passed are deleted.

The simulator plays in real time, so more --jobs than about one for each core of the computer
give false failures."""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ci_test     # noqa: E402

# the longest (5 to 2 minutes), first: so that none of them is left over at the end
LONG = ["44", "29", "21", "58", "59", "52", "46", "55", "48", "25", "60", "20", "64", "22"]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sim-binary", default=os.path.join(HERE, "..", "..", "sim", "build", "straempler-sim"))
    ap.add_argument("--out", default="ci-out", help="output directory: a folder and a .txt for each phase (default ci-out)")
    ap.add_argument("--jobs", type=int, default=2, help="phases at a time (default 2)")
    ap.add_argument("--phases", help="only these phases, e.g. 29,36")
    a = ap.parse_args()
    sim, out = os.path.abspath(a.sim_binary), os.path.abspath(a.out)
    phases = a.phases.split(",") if a.phases else list(ci_test.PHASES)
    unknown = [p for p in phases + LONG if p not in ci_test.PHASES]
    if unknown:
        sys.exit(f"no phase {', '.join(unknown)}; there are {', '.join(ci_test.PHASES)}")
    phases.sort(key=lambda p: LONG.index(p) if p in LONG else len(LONG))
    os.makedirs(out, exist_ok=True)
    start = time.monotonic()
    ci_test.OUT = out
    base = ci_test.base_card(sim)

    def run(p):
        t, name = time.monotonic(), os.path.join(out, f"phase-{p}")
        shutil.rmtree(name, ignore_errors=True)
        with open(name + ".txt", "w") as f:
            code = subprocess.run([sys.executable, "-u", ci_test.__file__, "--phases", p, "--base", base,
                                   "--sim-binary", sim, "--out", name], stdout=f, stderr=subprocess.STDOUT).returncode
        text = open(name + ".txt").read()
        bad = re.findall(r"^FAIL.*", text, re.M)
        ok = len(re.findall(r"^ok ", text, re.M))
        if not bad and (code or not ok or "\nall checks passed" not in text):
            bad.append(f"FAIL  it did not run to its end (exit code {code})")
        if bad:
            bad += ["  (the end of its output)"] + ["  " + x for x in text.splitlines()[-12:]]
        else:
            for f in os.listdir(name):
                if f.endswith(".img"):
                    os.remove(os.path.join(name, f))
        failed = sum(b.startswith("FAIL") for b in bad)
        print("\n".join([f"phase {p}: {ok} ok, {failed} failed, {time.monotonic() - t:.0f} s"] + bad), flush=True)
        return ok, failed

    with ThreadPoolExecutor(max(1, a.jobs)) as pool:
        done = list(pool.map(run, phases))
    failed = sum(d[1] for d in done)
    print(f"\n{sum(d[0] for d in done)} ok, {failed} failed; {len(done)} of {len(ci_test.PHASES)} phases, "
          f"{time.monotonic() - start:.0f} s" + ("" if failed else "\nall checks passed"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
