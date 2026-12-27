#!/usr/bin/env python3
"""The simulator's CI (ci_test.py) in groups of phases, two groups at a time (--jobs), in less
time than one after the other. Each group is a process with a card, a port and an output folder of its own.

    tools/testharness/ci_par.py [--sim-binary BIN] [--out ci-out] [--jobs 2]
    tools/testharness/ci_par.py --phases 29,36      only these (and what they need)

A phase may use what an earlier one left on the card or in a variable. The variables are looked
after here (functions and plain settings of left-out phases are kept, a missing one stops the
run); what is on the card is in GROUPS: phase 1 makes the card, 8 needs 5's upload, 26 needs 25's
preset, 31 a sound decoded in 26 or 27 (--phases 25,26,27,31). The phases that are functions of their own (after the last one in main()) need nothing: they can be in any group.
A phase in no group, or one that did not run, fails the CI.

The simulator plays in real time, so more --jobs than about one for each core of the computer
give false failures."""
import argparse
import ast
import os
import re
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
CI = os.path.join(HERE, "ci_test.py")
# the longest first
GROUPS = [
    ["1", "25", "26", "27", "28", "29", "30", "31"],
    ["1", "44", "59", "42", "38", "37", "39"],
    ["1", "52", "48", "53", "49", "54", "64", "65"],
    ["1", "58", "61", "40", "50", "63", "41"],
    ["1", "60", "55", "51", "43", "57", "62"],
    ["1", "6", "13", "14", "15", "16", "17", "18", "46", "47"],
    ["1", "2", "3", "5", "5a", "5b", "6", "7", "8", "9", "10", "11", "12"],
    ["1", "32", "33", "34", "35", "36"],
    ["1", "19", "20", "21"],
    ["1", "22", "23", "24"],
]
SCOPES = (ast.FunctionDef, ast.Lambda, ast.ListComp, ast.SetComp, ast.DictComp, ast.GeneratorExp)


class Phases:
    """ci_test.py's main() by phase: a statement belongs to the last  print("== N: ...")  before
    it, a call of a function that prints one to that one"""

    def __init__(self):
        self.src = open(CI).read()
        self.tree = ast.parse(self.src)
        funcs = {n.name: n for n in self.tree.body if isinstance(n, ast.FunctionDef)}
        self.main = funcs["main"]
        alone = {name: self.mark(n) for name, n in funcs.items() if name != "main" and self.mark(n)}
        self.of, self.names, self.alone = [], [], []        # each statement's phase; all of them, in order
        now = "start"
        for st in self.main.body:
            call = st.value if isinstance(st, ast.Expr) and isinstance(st.value, ast.Call) else None
            name = getattr(call.func, "id", "") if call else ""
            if name in alone:
                self.of.append(alone[name])
                self.alone.append(alone[name])
                now = "end"
                continue
            m = self.mark(st) if name == "print" else None
            now = m or ("end" if name == "print" and "check(s) failed" in ast.unparse(st) else now)
            if m:
                self.names.append(m)
            self.of.append(now)
        self.names += self.alone
        if set(alone.values()) != set(self.alone):
            sys.exit(f"ci_test.py: phases never called in main(): {set(alone.values()) - set(self.alone)}")
        self.local = self.used(self.main, ast.Store)

    @staticmethod
    def mark(node):
        for n in ast.walk(node):
            if isinstance(n, ast.Call) and getattr(n.func, "id", "") == "print" and n.args:
                m = re.match(r"""f?['"]== (\w+):""", ast.unparse(n.args[0]))
                if m:
                    return m.group(1)
        return None

    def used(self, node, ctx):
        """the names of main()'s own scope that node reads (ctx Load) or sets (Store)"""
        out = set()

        def inner(m):       # a scope of its own: what it reads and does not define
            own = {a.arg for x in ast.walk(m) if isinstance(x, ast.arguments) for a in x.args + x.kwonlyargs}
            own |= {x.id for x in ast.walk(m) if isinstance(x, ast.Name) and isinstance(x.ctx, ast.Store)}
            return {x.id for x in ast.walk(m) if isinstance(x, ast.Name) and isinstance(x.ctx, ast.Load)} - own

        def go(m, top=False):
            if isinstance(m, SCOPES) and not top:
                if ctx is ast.Load and not isinstance(m, ast.FunctionDef):
                    out.update(inner(m))
                elif ctx is ast.Store and isinstance(m, ast.FunctionDef):
                    out.add(m.name)
                return
            if isinstance(m, ast.Name) and isinstance(m.ctx, ctx):
                out.add(m.id)
            for c in ast.iter_child_nodes(m):
                go(c)
        go(node, node is self.main)
        return out

    def only(self, phases):
        """main()'s statements for these phases; what they need of others and do not get"""
        kept, have, missing = [], set(), []
        for st, p in zip(self.main.body, self.of):
            wanted = p in phases or p in ("start", "end")
            keep = wanted or isinstance(st, ast.FunctionDef) or (self.plain(st) and self.used(st.value, ast.Load) & self.local <= have)
            if not keep:
                continue
            if wanted and not isinstance(st, ast.FunctionDef):
                need = (self.used(st, ast.Load) & self.local) - have - self.used(st, ast.Store)
                if need:
                    missing.append(f"phase {p}, line {st.lineno}: {', '.join(sorted(need))}")
            kept.append(st)
            have |= self.used(st, ast.Store)
        return kept, missing

    @staticmethod
    def plain(st):
        """an assignment that runs nothing: a command string, a number, a lambda"""
        if not isinstance(st, ast.Assign):
            return False
        targets = [e for t in st.targets for e in (t.elts if isinstance(t, ast.Tuple) else [t])]
        return all(isinstance(e, ast.Name) for e in targets) and (
            isinstance(st.value, ast.Lambda)
            or not any(isinstance(m, (ast.Call, ast.Subscript)) for m in ast.walk(st.value)))


def run_group(phases, sim, out):
    """in the group's own process"""
    ph = Phases()
    ph.main.body, missing = ph.only(phases)
    if missing:
        sys.exit("these need more phases before them:\n  " + "\n  ".join(missing))
    sys.argv = [CI, "--sim-binary", sim, "--out", out]
    g = {"__name__": "ci_group", "__file__": CI}
    exec(compile(ph.tree, CI, "exec"), g)
    g["main"]()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sim-binary", default=os.path.join(HERE, "..", "..", "sim", "build", "straempler-sim"))
    ap.add_argument("--out", default="ci-out", help="output directory: a folder and a .txt for each group (default ci-out)")
    ap.add_argument("--jobs", type=int, default=2, help="groups at a time (default 2)")
    ap.add_argument("--phases", help="only these phases, in one group, e.g. 29,36")
    ap.add_argument("--group", help=argparse.SUPPRESS)
    a = ap.parse_args()
    sim, out = os.path.abspath(a.sim_binary), os.path.abspath(a.out)
    if a.group:
        return run_group(a.group.split(","), sim, out)

    ph = Phases()
    groups = GROUPS
    if a.phases:
        groups = [["1"] + [p for p in a.phases.split(",") if p != "1"]]
    unknown = {p for g in groups for p in g} - set(ph.names)
    left_out = [p for p in ph.names if not any(p in g for g in groups)] if not a.phases else []
    if unknown or left_out:
        sys.exit(f"GROUPS (ci_par.py) and ci_test.py differ: unknown phases {sorted(unknown)}, in no group {left_out}")
    for g in groups:
        missing = ph.only(g)[1]
        if missing:
            sys.exit(f"phases {', '.join(g)} need more before them:\n  " + "\n  ".join(missing))
    os.makedirs(out, exist_ok=True)
    start = time.monotonic()

    def run(i):
        t, g = time.monotonic(), groups[i]
        name = os.path.join(out, f"group-{i}")
        with open(name + ".txt", "w") as f:
            code = subprocess.run([sys.executable, "-u", os.path.abspath(__file__), "--group", ",".join(g),
                                   "--sim-binary", sim, "--out", name], stdout=f, stderr=subprocess.STDOUT).returncode
        text = open(name + ".txt").read()
        ran = set(re.findall(r"^== (\w+):", text, re.M))
        bad = re.findall(r"^FAIL.*", text, re.M)
        if set(g) - ran:
            bad.append(f"FAIL  phases that did not run: {', '.join(sorted(set(g) - ran))}")
        if code and not bad:
            bad.append(f"FAIL  exit code {code}")
        if bad:
            bad += ["  (the end of its output)"] + ["  " + x for x in text.splitlines()[-12:]]
        ok = len(re.findall(r"^ok ", text, re.M))
        print("\n".join([f"phases {', '.join(g)}: {ok} ok, {sum(b.startswith('FAIL') for b in bad)} failed, "
                         f"{time.monotonic() - t:.0f} s ({name}.txt)"] + bad), flush=True)
        return ok, sum(b.startswith("FAIL") for b in bad), ran

    with ThreadPoolExecutor(max(1, a.jobs)) as pool:
        done = list(pool.map(run, range(len(groups))))
    ran = set().union(*(d[2] for d in done))
    failed = sum(d[1] for d in done)
    print(f"\n{sum(d[0] for d in done)} ok, {failed} failed; {len(ran)} of {len(ph.names)} phases, "
          f"{time.monotonic() - start:.0f} s" + ("" if failed else "\nall checks passed"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
