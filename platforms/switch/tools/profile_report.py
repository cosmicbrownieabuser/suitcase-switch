#!/usr/bin/env python3
"""Turn a profile from the Switch build's sampler (platforms/switch/source/switch_profiler.cpp) into
function names, with the ELF of the same build.

    profile_report.py PROFILE --elf Suitcase-RUUE01_00.elf [--nm aarch64-none-elf-nm] [--windows 20-40,52]
    profile_report.py PROFILE --symbols nm.txt ...
    profile_report.py PROFILE --elf ... --thread c     (Aurora's pipeline thread instead of the main thread)

--windows picks the timing windows to count (the numbers of the log's "timing #n" lines); without it,
every sample counts. Prints, as shares of the samples:
  * self: the function the main thread was in;
  * inclusive: every function on the sample's chain of calls, once per sample;
  * callers: for the busiest functions, who called them;
  * stacks: the innermost few calls of each sample.

Adapted from Alek's Ultimate NX Edition of Dusklight (platforms/switch/tools/profile_report.py, CC0).
"""
import argparse
import bisect
import collections
import re
import shutil
import subprocess
import sys

OUTSIDE = "[outside the NRO]"
NO_SYMBOL = "[no symbol]"


def read_symbols(lines):
    """`nm -C -n --defined-only` output -> sorted (addresses, names) of the code symbols."""
    found = []
    for line in lines:
        parts = line.rstrip("\n").split(" ", 2)
        if len(parts) < 3 or parts[1] not in ("T", "t", "W", "w"):
            continue
        try:
            found.append((int(parts[0], 16), parts[2]))
        except ValueError:
            continue
    found.sort()
    return [a for a, _ in found], [n for _, n in found]


def parse_windows(text):
    chosen = set()
    for part in text.split(","):
        part = part.strip()
        if not part:
            continue
        if "-" in part:
            lo, hi = part.split("-", 1)
            chosen.update(range(int(lo), int(hi) + 1))
        else:
            chosen.add(int(part))
    return chosen


def read_profile(lines, thread="s"):
    """-> (anchor offset or None, [(window, pc, lr, [return addresses])]) for one thread ('s' the main thread,
    'c' the pipeline thread). '-' (outside the NRO) is None."""
    anchor = None
    samples = []
    window = 1
    for line in lines:
        if line.startswith("#"):
            m = re.search(r"start_sampler at ([0-9a-fA-F]+)", line)
            if m:
                anchor = int(m.group(1), 16)
            continue
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "w" and len(parts) == 2:
            window = int(parts[1], 16) + 1
            continue
        if parts[0] != thread or len(parts) < 3:
            continue
        values = [None if p == "-" else int(p, 16) for p in parts[1:]]
        samples.append((window, values[0], values[1], values[2:]))
    return anchor, samples


class Symbolizer:
    def __init__(self, addrs, names):
        self.addrs, self.names = addrs, names
        self.cache = {}

    def __call__(self, offset):
        if offset is None:
            return OUTSIDE
        name = self.cache.get(offset)
        if name is None:
            i = bisect.bisect_right(self.addrs, offset) - 1
            name = self.names[i] if i >= 0 else NO_SYMBOL
            self.cache[offset] = name
        return name


def short(name, width=150):
    return name if len(name) <= width else name[: width - 3] + "..."


def chain_of(sym, pc, lr, rets):
    """The functions from the innermost out. A return address points after its call, so it is looked up a
    byte earlier. LR is the caller only for a function that has no frame record of its own (one that calls
    nothing, or one still in its prologue): when LR's function is the PC's own, or the first record's, it
    adds nothing."""
    inner = sym(pc)
    callers = [sym(r - 1) for r in rets if r is not None]
    if lr is not None:
        lr_fn = sym(lr - 1)
        if lr_fn != inner and (not callers or lr_fn != callers[0]):
            callers.insert(0, lr_fn)
    chain = [inner]
    for c in callers:
        if c != chain[-1]:
            chain.append(c)
    return chain


def report(samples, sym, top, depth, out):
    n = len(samples)
    if n == 0:
        print("no samples", file=out)
        return
    self_count = collections.Counter()
    incl = collections.Counter()
    stacks = collections.Counter()
    callers = collections.defaultdict(collections.Counter)
    for _, pc, lr, rets in samples:
        chain = chain_of(sym, pc, lr, rets)
        self_count[chain[0]] += 1
        for name in set(chain):
            incl[name] += 1
        stacks[" <- ".join(short(c, 60) for c in chain[:depth])] += 1
        callers[chain[0]][chain[1] if len(chain) > 1 else "(none)"] += 1

    def pct(c):
        return f"{100.0 * c / n:6.2f}%"

    print(f"{n} samples (about {n * 4 / 1000:.0f} s of the thread)", file=out)
    print(f"\n== self: where the thread was (top {top}) ==", file=out)
    for name, c in self_count.most_common(top):
        print(f"{pct(c)}  {short(name)}", file=out)
    print(f"\n== inclusive: the function or something it called (top {top}) ==", file=out)
    for name, c in incl.most_common(top):
        print(f"{pct(c)}  {short(name)}", file=out)
    print("\n== callers of the busiest functions ==", file=out)
    for name, c in self_count.most_common(12):
        print(f"{pct(c)}  {short(name)}", file=out)
        for caller, cc in callers[name].most_common(5):
            print(f"           {pct(cc)} from {short(caller, 130)}", file=out)
    print(f"\n== stacks, innermost {depth} calls (top {top}) ==", file=out)
    for name, c in stacks.most_common(top):
        print(f"{pct(c)}  {name}", file=out)


def find_nm(preferred):
    for candidate in (preferred, "aarch64-none-elf-nm", "aarch64-linux-gnu-nm", "llvm-nm", "nm"):
        if candidate and shutil.which(candidate):
            return candidate
    raise SystemExit("no nm found; pass --nm")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("profile")
    ap.add_argument("--elf")
    ap.add_argument("--nm", default=None)
    ap.add_argument("--symbols", help="a saved 'nm -C -n --defined-only' listing instead of --elf")
    ap.add_argument("--windows", help="timing windows to count, e.g. 20-40,52")
    ap.add_argument("--thread", choices=("s", "c"), default="s", help="s: the main thread, c: the pipeline thread")
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--depth", type=int, default=4)
    a = ap.parse_args(argv)
    if a.symbols:
        with open(a.symbols, encoding="utf-8", errors="replace") as f:
            addrs, names = read_symbols(f)
    elif a.elf:
        nm = subprocess.run([find_nm(a.nm), "-C", "-n", "--defined-only", a.elf],
                            check=True, capture_output=True, text=True)
        addrs, names = read_symbols(nm.stdout.splitlines())
    else:
        ap.error("--elf or --symbols")
    with open(a.profile, encoding="utf-8", errors="replace") as f:
        anchor, samples = read_profile(f, a.thread)
    sym = Symbolizer(addrs, names)
    if anchor is not None and not sym(anchor).startswith("suitcase::sw::start_sampler"):
        print(f"warning: start_sampler is not at {anchor:x} in this ELF ({sym(anchor)}): "
              "the ELF is from another build, and the names below are wrong", file=sys.stderr)
    if a.windows:
        chosen = parse_windows(a.windows)
        samples = [s for s in samples if s[0] in chosen]
        print(f"windows {a.windows}")
    report(samples, sym, a.top, a.depth, sys.stdout)


if __name__ == "__main__":
    main()
