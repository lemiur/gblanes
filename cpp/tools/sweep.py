"""Run `recall` over a folder of ROMs, and compare what two builds make of them.

    python sweep.py run <recall.exe> <ROMs> <output> [--million 5] [--jobs 8] [--timeout 600]
                    [--sample N] [--only name ...] [--scratch folder] [--listings folder]
    python sweep.py compare <output of one build> <output of another> [--gate]

`run` writes what `recall` says about each ROM to a file of its own. It skips those that
are done already, so it can be stopped and started again, but only with the same build.
With `--sample` it takes only some of the ROMs, always the same ones, and with `--only`
those with one of these texts in their name. An analysis that
takes longer than `--timeout` seconds is cut off; it is tried again if a later run allows
more. With `--listings` the files of `gblanes` are written as well, from the same analysis.
Keep the ROMs and listings outside this folder: they must not get into a repository.

`compare` adds up the ROMs that both builds finished, and names every ROM that got worse
or that one of them did not finish. With `--gate` it fails if there is anything to look at.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import random
import re
import subprocess
import sys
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
# More of these in any ROM is worse, no matter what the sum over all ROMs says.
WORSE = ("missed", "impossible", "wrong registers", "wrong pointers")
# A listing that grows by more than this may have taken data for code.
GROWTH = 1.3
DONE, CUT_OFF, FAILED = "done", "cut off", "failed"


def outcome(text):
    """How a run ended, and the time limit it had, if it is known."""
    end = text.rstrip().rsplit("\n", 1)[-1]
    if m := re.match(r"stopped after (\d+) s", end):
        return CUT_OFF, int(m[1])
    if not end.startswith("exit 0,"):
        return FAILED, None
    limit = re.search(r"limit (\d+) s", end)
    return CUT_OFF if "; INCOMPLETE" in text else DONE, int(limit[1]) if limit else None


def finished(path, timeout):
    if not os.path.exists(path):
        return False
    with open(path, encoding="utf-8") as f:
        how, limit = outcome(f.read())
    return how == DONE or (how == CUT_OFF and limit is not None and limit >= timeout)


def same_build(args):
    """Results of different builds in one folder could not be told apart."""
    with open(args.recall, "rb") as f:
        build = {"recall": hashlib.sha256(f.read()).hexdigest(), "million": args.million}
    path = os.path.join(args.output, "build.json")
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            if json.load(f) != build:
                sys.exit(f"{args.output} has results of another build or another --million; use a new folder")
        return
    if any(name.endswith(".txt") for name in os.listdir(args.output)):
        print(f"note: {args.output} does not say which build its results are from", flush=True)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(build, f)


def run(args):
    # Windows does not start a program by a relative path with forward slashes.
    args.recall = os.path.abspath(args.recall)
    roms = sorted(f for f in os.listdir(args.roms) if f.lower().endswith((".gb", ".gbc")))
    if args.sample:
        roms = sorted(random.Random(1).sample(roms, min(args.sample, len(roms))))
    if args.only:
        roms = [r for r in roms if any(o.lower() in r.lower() for o in args.only)]
    os.makedirs(args.output, exist_ok=True)
    same_build(args)
    env = dict(os.environ, WRONG="1")
    if args.scratch:
        args.scratch = os.path.abspath(args.scratch)
        os.makedirs(args.scratch, exist_ok=True)
        env["TMP"] = env["TEMP"] = env["TMPDIR"] = args.scratch
    if args.listings:
        args.listings = os.path.abspath(args.listings)
        os.makedirs(args.listings, exist_ok=True)
        env["LISTING"] = args.listings

    def one(rom):
        out = os.path.join(args.output, rom + ".txt")
        if finished(out, args.timeout):
            return None
        start = time.time()
        command = [args.recall, os.path.join(args.roms, rom), str(args.million), str(args.timeout)]
        try:
            # `recall` stops the analysis itself and still reports what it has. This is only
            # for the case that it hangs.
            r = subprocess.run(command, stdin=subprocess.DEVNULL, capture_output=True, encoding="utf-8",
                               errors="replace", env=env, timeout=2 * args.timeout + 60)
            text, end = r.stdout + r.stderr, f"exit {r.returncode}"
        except subprocess.TimeoutExpired:
            text, end = "", f"stopped after {args.timeout} s"
        seconds = time.time() - start
        text = f"{text}\n{end}, {seconds:.1f} s, limit {args.timeout} s\n"
        with open(out + ".part", "w", encoding="utf-8") as f:
            f.write(text)
        os.replace(out + ".part", out)
        return outcome(text)[0], seconds, rom

    done, start = 0, time.time()
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for r in pool.map(one, roms):
            done += 1
            if r and (r[0] != DONE or r[1] > 120):
                print(f"{r[0]}, {r[1]:.0f} s: {r[2]}", flush=True)
            if done % 100 == 0:
                print(f"{done} of {len(roms)} after {time.time() - start:.0f} s", flush=True)
    print(f"{done} ROMs, {time.time() - start:.0f} s")


def read(folder):
    """The counts of each ROM that was finished, and how each of them ended."""
    counts, ends = {}, {}
    for name in os.listdir(folder):
        if not name.endswith(".txt"):
            continue
        with open(os.path.join(folder, name), encoding="utf-8") as f:
            text = f.read()
        rom = name[:-4]
        ends[rom] = outcome(text)[0]
        found = {k: re.search(p, text) for k, p in COUNTS.items()}
        if ends[rom] == DONE:
            if all(found.values()):
                counts[rom] = {k: int(m[1]) for k, m in found.items()}
            else:
                ends[rom] = FAILED
    return counts, ends


def compare(args):
    (a, ends_a), (b, ends_b) = read(args.first), read(args.second)
    both = sorted(a.keys() & b.keys())
    print(f"{len(a)} and {len(b)} ROMs finished, {len(both)} by both\n")
    print(f"{'':18}{'first':>12}{'second':>12}{'ROMs with more':>16}{'with fewer':>12}")
    for k in COUNTS:
        more = sum(b[r][k] > a[r][k] for r in both)
        fewer = sum(b[r][k] < a[r][k] for r in both)
        print(f"{k:18}{sum(a[r][k] for r in both):>12}{sum(b[r][k] for r in both):>12}{more:>16}{fewer:>12}")
    for k in WORSE:
        changed = sorted((b[r][k] - a[r][k], r) for r in both if b[r][k] != a[r][k])
        if changed:
            print(f"\n{k}, second minus first:")
        for n, r in changed[:15] + changed[15:][-15:]:
            print(f"  {n:+6}  {r}")

    # What is cut off depends on the speed of the computer, so it is not part of the sums.
    tried = sorted(ends_a.keys() & ends_b.keys())
    left_out = [r for r in tried if r not in a or r not in b]
    if left_out:
        print("\nnot in the sums, first and second:")
    for r in left_out:
        print(f"  {ends_a[r]:>8} {ends_b[r]:>8}  {r}")
    if only := len(ends_a.keys() ^ ends_b.keys()):
        print(f"\n{only} ROMs were only given to one of the builds")

    look = [f"{r}: {k} {a[r][k]} -> {b[r][k]}" for r in both for k in WORSE if b[r][k] > a[r][k]]
    look += [f"{r}: code {a[r]['code']} -> {b[r]['code']}" for r in both if b[r]["code"] > GROWTH * a[r]["code"]]
    look += [f"{r}: {ends_a[r]} -> {ends_b[r]}" for r in tried if r in a and r not in b]
    print(f"\n{len(look)} to look at before the second build replaces the first" + (":" if look else ""))
    for line in sorted(look):
        print(f"  {line}")
    if args.gate and (look or not both):
        sys.exit(1)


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
    p.add_argument("--only", nargs="+")
    p.add_argument("--scratch")
    p.add_argument("--listings")
    p.set_defaults(do=run)
    p = commands.add_parser("compare")
    p.add_argument("first")
    p.add_argument("second")
    p.add_argument("--gate", action="store_true")
    p.set_defaults(do=compare)
    args = parser.parse_args()
    args.do(args)


if __name__ == "__main__":
    main()
