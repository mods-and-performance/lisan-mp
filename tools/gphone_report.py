#!/usr/bin/env python3
"""Reads one /gphone session (docs/GAME-PHONE.md) and prints what the game's phone did.

    python tools/gphone_report.py --trace %LOCALAPPDATA%/victory/mods/ViceTrace.log --vimp path/to/vimp.log

From ViceTrace.log (ViceHook's tracer, with our "=== gphone:" markers):
- trace: every native call logged in a capture (phone open) that the baseline (phone closed) never made,
  grouped by the script thread that made it: the phone's own scripts and the UI natives they drive;
- count: the last two `/gphone count` reports side by side: natives called only, or far more, in the second.
From vimp.log: the watch's lines (phone task, pad, controls, scripts, objects near the hands, open attempts).
"""
import argparse
import re
import sys
from collections import defaultdict

TS = r"\[(\d\d:\d\d:\d\d\.\d\d\d)\] "
CALL = re.compile(TS + r"thread (-?\d+)  (\S+?)\((.*)\)(?: -> (.*))?$")
MARK = re.compile(TS + r"=== gphone: (.*)$")
COUNT_HEAD = re.compile(TS + r"count over ([\d.]+) s:")
COUNT_ROW = re.compile(TS + r"\s*(\d+)\s+([\d.]+)/s\s+(\S+)$")


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return [l.rstrip("\n") for l in f]


def trace_report(lines):
    """Calls per window: 'baseline', 'capture N' and None (outside our windows)."""
    window = None
    calls = defaultdict(lambda: defaultdict(set))  # window -> (thread, native) -> {args -> ret}
    order = []
    for l in lines:
        m = MARK.match(l)
        if m:
            text = m.group(2)
            if text.startswith("baseline begin"):
                window = "baseline"
            elif text.startswith("capture") and " begin" in text:
                window = "capture " + text.split()[1]
            elif text.endswith("end") or " end " in text or text.startswith("trace off"):
                window = None
            if window and window not in order:
                order.append(window)
            continue
        m = CALL.match(l)
        if m and window:
            _, thread, name, args, ret = m.groups()
            calls[window][(thread, name)].add((args, ret or ""))
    base = calls.get("baseline", {})
    base_natives = {n for (_, n) in base}
    base_threads = {t for (t, _) in base}
    caps = [w for w in order if w.startswith("capture")]
    print("== trace: %d baseline calls, %d captures" % (sum(len(v) for v in base.values()), len(caps)))
    if not caps:
        print("   no capture: the phone was never seen open (task check or F7)")
    for w in caps:
        print("-- %s" % w)
        by_thread = defaultdict(list)
        for (thread, name), seen in sorted(calls[w].items()):
            new_native = name not in base_natives
            new_calls = seen - base.get((thread, name), set())
            if not new_native and not new_calls:
                continue
            by_thread[thread].append((name, new_native, sorted(new_calls)))
        for thread, rows in sorted(by_thread.items(), key=lambda kv: -len(kv[1])):
            tag = "" if thread in base_threads else "   (a thread the baseline never saw)"
            print("   thread %s: %d natives%s" % (thread, len(rows), tag))
            for name, new_native, seen in rows:
                print("     %s%s" % (name, "   NEW" if new_native else ""))
                for args, ret in seen[:6]:
                    print("        (%s)%s" % (args, " -> " + ret if ret else ""))
                if len(seen) > 6:
                    print("        ... %d more distinct calls" % (len(seen) - 6))


def count_report(lines):
    reports, label, cur = [], None, None
    for l in lines:
        m = MARK.match(l)
        if m and m.group(2).startswith("count "):
            label = m.group(2)[len("count "):]
            continue
        m = COUNT_HEAD.match(l)
        if m:
            cur = {"label": label or "count %d" % (len(reports) + 1), "secs": float(m.group(2)), "rate": {}}
            reports.append(cur)
            label = None
            continue
        m = COUNT_ROW.match(l)
        if m and cur is not None:
            cur["rate"][m.group(4)] = float(m.group(3))
    print("== count: %d reports" % len(reports))
    if len(reports) < 2:
        return
    a, b = reports[-2], reports[-1]
    print("   '%s' (%.0f s) against '%s' (%.0f s): natives only in, or 3x more in, the second" % (a["label"], a["secs"], b["label"], b["secs"]))
    rows = []
    for name, rb in b["rate"].items():
        ra = a["rate"].get(name, 0.0)
        if ra == 0.0 or rb >= 3 * ra:
            rows.append((name, ra, rb))
    rows.sort(key=lambda r: (r[1] != 0.0, -r[2]))
    for name, ra, rb in rows[:120]:
        print("     %-56s %8.1f/s -> %8.1f/s%s" % (name, ra, rb, "   NEW" if ra == 0 else ""))
    gone = [n for n in a["rate"] if n not in b["rate"]]
    if gone:
        print("   not called in the second: %s" % ", ".join(sorted(gone)[:40]))


def vimp_report(lines):
    keep = re.compile(r"gphone: (phone |pad \+|control \+|script [+-]|object [+-]|open:|F7|ui: chose|trace:|status)")
    rows = [l for l in lines if keep.search(l)]
    print("== vimp.log: %d watch lines" % len(rows))
    for l in rows[:400]:
        print("   " + l[l.find("gphone:"):])


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--trace", help="ViceTrace.log")
    ap.add_argument("--vimp", help="vimp.log")
    args = ap.parse_args()
    if not args.trace and not args.vimp:
        ap.error("give --trace and/or --vimp")
    if args.trace:
        lines = read(args.trace)
        trace_report(lines)
        count_report(lines)
    if args.vimp:
        vimp_report(read(args.vimp))
    return 0


if __name__ == "__main__":
    sys.exit(main())
