"""Run `recall` over a folder of ROMs, and compare what two builds make of them.

    python sweep.py run <recall.exe> <ROMs> <output> [--million 5] [--jobs 8] [--timeout 600]
                    [--sample N] [--scratch folder]
    python sweep.py compare <output of one build> <output of another>

`run` writes what `recall` says about each ROM to a file of its own. It skips those that
are done already, so it can be stopped and started again. With `--sample` it takes only
some of the ROMs, always the same ones. Keep the ROMs outside this folder: they must not
get into a repository.
"""
import argparse
import concurrent.futures
import os
import random
import re
import subprocess
import time

COUNTS = {
    "missed": r"(\d+) missed",
    "impossible": r"(\d+) thought impossible",
    "code": r"analysis found (\d+)",
    "certain code": r"\((\d+) without guessing",
    "known registers": r"registers: (\d+) of",
    "wrong registers": r"known, (\d+) of those wrong",
    "right pointers": r"used, (\d+) right",
    "wrong pointers": r"addresses\), (\d+) wrong",
    "unknown pointers": r"wrong, (\d+) unknown",
}
MISTAKES = ("impossible", "wrong registers", "wrong pointers")


def finished(path):
    if not os.path.exists(path):
        return False
    with open(path, encoding="utf-8") as f:
        return f.read().rstrip().rsplit("\n", 1)[-1].startswith(("exit 0,", "stopped after"))


def run(args):
    roms = sorted(f for f in os.listdir(args.roms) if f.lower().endswith((".gb", ".gbc")))
    if args.sample:
        roms = sorted(random.Random(1).sample(roms, min(args.sample, len(roms))))
    os.makedirs(args.output, exist_ok=True)
    env = dict(os.environ, WRONG="1")
    if args.scratch:
        os.makedirs(args.scratch, exist_ok=True)
        env["TMP"] = env["TEMP"] = env["TMPDIR"] = args.scratch

    def one(rom):
        out = os.path.join(args.output, rom + ".txt")
        if finished(out):
            return None
        start = time.time()
        command = [args.recall, os.path.join(args.roms, rom), str(args.million)]
        try:
            r = subprocess.run(command, stdin=subprocess.DEVNULL, capture_output=True, encoding="utf-8",
                               errors="replace", env=env, timeout=args.timeout)
            text, end = r.stdout + r.stderr, f"exit {r.returncode}"
        except subprocess.TimeoutExpired:
            text, end = "", f"stopped after {args.timeout} s"
        seconds = time.time() - start
        with open(out + ".part", "w", encoding="utf-8") as f:
            f.write(f"{text}\n{end}, {seconds:.1f} s\n")
        os.replace(out + ".part", out)
        return end, seconds, rom

    done, start = 0, time.time()
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for r in pool.map(one, roms):
            done += 1
            if r and (r[0] != "exit 0" or r[1] > 120):
                print(f"{r[0]}, {r[1]:.0f} s: {r[2]}", flush=True)
            if done % 100 == 0:
                print(f"{done} of {len(roms)} after {time.time() - start:.0f} s", flush=True)
    print(f"{done} ROMs, {time.time() - start:.0f} s")


def read(folder):
    out = {}
    for name in os.listdir(folder):
        if not name.endswith(".txt"):
            continue
        with open(os.path.join(folder, name), encoding="utf-8") as f:
            text = f.read()
        found = {k: re.search(p, text) for k, p in COUNTS.items()}
        if all(found.values()):
            out[name[:-4]] = {k: int(m[1]) for k, m in found.items()}
    return out


def compare(args):
    a, b = read(args.first), read(args.second)
    both = sorted(a.keys() & b.keys())
    print(f"{len(a)} and {len(b)} ROMs with a result, {len(both)} in both\n")
    print(f"{'':18}{'first':>12}{'second':>12}{'ROMs with more':>16}{'with fewer':>12}")
    for k in COUNTS:
        more = sum(b[r][k] > a[r][k] for r in both)
        fewer = sum(b[r][k] < a[r][k] for r in both)
        print(f"{k:18}{sum(a[r][k] for r in both):>12}{sum(b[r][k] for r in both):>12}{more:>16}{fewer:>12}")
    for k in MISTAKES:
        changed = sorted((b[r][k] - a[r][k], r) for r in both if b[r][k] != a[r][k])
        if changed:
            print(f"\n{k}, second minus first:")
        for n, r in changed[:15] + changed[15:][-15:]:
            print(f"  {n:+6}  {r}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(required=True)
    p = commands.add_parser("run")
    p.add_argument("recall")
    p.add_argument("roms")
    p.add_argument("output")
    p.add_argument("--million", type=int, default=5)
    p.add_argument("--jobs", type=int, default=8)
    p.add_argument("--timeout", type=int, default=600)
    p.add_argument("--sample", type=int)
    p.add_argument("--scratch")
    p.set_defaults(do=run)
    p = commands.add_parser("compare")
    p.add_argument("first")
    p.add_argument("second")
    p.set_defaults(do=compare)
    args = parser.parse_args()
    args.do(args)


if __name__ == "__main__":
    main()
