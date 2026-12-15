#!/usr/bin/env python3
"""Guess which unnamed natives could carry a given name, from the code layout.

The game's native handlers are laid out in runs sorted by name (the NativeDB's
"corroborated" confidence relies on the same fact). A sort key where a name
sorts after every longer name with the same prefix fits the runs we see
(ADD_EXPLOSION_WITH_USER_VFX before ADD_EXPLOSION). For each wanted name this
finds every run whose trusted neighbours bracket it, and prints the unnamed
natives between those neighbours: the candidates for that name. It is a guess
that narrows a search to a handful of ids for in-game probing, not a proof.

    python tools/native_bracket.py CREATE_MOBILE_PHONE TASK_USE_MOBILE_PHONE
    python tools/native_bracket.py --file names.txt
"""
import argparse
import json
import os
import sys

TRUSTED = ("corroborated", "inferred-high")
HERE = os.path.dirname(os.path.abspath(__file__))
DB = os.path.join(HERE, "..", "vicehook", "data", "natives-1794606036.json")


def key(name):
    return name + "\x7f"


def trusted(conf):
    return conf in TRUSTED or conf.startswith("verified")


def load(path):
    natives = json.load(open(path, encoding="utf-8"))["natives"]
    rows = sorted(natives.items(), key=lambda kv: int(kv[1]["rva"], 16))
    return [(int(v["rva"], 16), k, v) for k, v in rows]


def runs(rows):
    """Runs of trusted names whose sort keys increase with the address."""
    good = [(i, r) for i, r in enumerate(rows)
            if trusted(r[2]["confidence"]) and not r[1].startswith("_")]
    out, cur = [], [good[0]]
    for g in good[1:]:
        if key(g[1][1]) > key(cur[-1][1][1]):
            cur.append(g)
        else:
            out.append(cur)
            cur = [g]
    out.append(cur)
    return [r for r in out if len(r) >= 2]


def bracket(rows, all_runs, want):
    hits = []
    for run in all_runs:
        for (ia, a), (ib, b) in zip(run, run[1:]):
            if key(a[1]) < key(want) < key(b[1]):
                cands = [rows[j] for j in range(ia + 1, ib)
                         if rows[j][2]["confidence"] == "unnamed"
                         or rows[j][1].startswith("_")]
                hits.append((a, b, cands))
    return hits


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("names", nargs="*")
    ap.add_argument("--file", help="one wanted name per line")
    ap.add_argument("--db", default=DB)
    ap.add_argument("--max", type=int, default=12,
                    help="skip brackets with more candidates than this")
    args = ap.parse_args()
    names = list(args.names)
    if args.file:
        names += [l.strip() for l in open(args.file) if l.strip() and not l.startswith("#")]
    if not names:
        ap.error("give names or --file")
    rows = load(args.db)
    all_runs = runs(rows)
    for want in names:
        print("== %s" % want)
        hits = bracket(rows, all_runs, want)
        shown = 0
        for a, b, cands in hits:
            if not cands or len(cands) > args.max:
                continue
            shown += 1
            print("  between %s (0x%X) and %s (0x%X):" % (a[1], a[0], b[1], b[0]))
            for rva, name, v in cands:
                print("    %s rva 0x%X args %d ret %s params %s [%s]" % (
                    v["id"], rva, v["args"], v["ret"], v["params"], v["confidence"]))
        if not shown:
            print("  no small bracket (%d brackets in total)" % len(hits))
    return 0


if __name__ == "__main__":
    sys.exit(main())
