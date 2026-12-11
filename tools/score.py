#!/usr/bin/env python3
"""Score detected beats and alarms against the MIT-BIH reference annotations.

Copyright 2026 Selman Altinay
SPDX-License-Identifier: Apache-2.0

Beats: ANSI/AAMI EC57 style matching, 150 ms window, scoring from 5 min on
(the standard excludes the first 5 minutes as the learning period).
Alarms: the reference alarms are the same rules (tools/alarmref.py) applied
to the cardiologists' beat annotations. A reference episode counts as found
if a detected episode of the same kind overlaps it; a detected episode that
overlaps no reference episode is a false alarm. Latency is the time from the
reference onset to the moment the monitor decided (sample time, i.e. the
algorithm's own latency; the system latency on QNX is reported separately).

Usage: score.py <rec-prefix> <run-prefix> [--json]
  <rec-prefix>.ref.csv   reference annotations (tools/wfdb2bin.py)
  <run-prefix>.beats.csv and .alarms.csv (vitals_offline or vitals_monitor)
"""
import bisect
import csv
import json
import statistics
import sys

sys.path.insert(0, __file__.rsplit("tools", 1)[0] + "tools")
import alarmref  # noqa: E402

FS = alarmref.FS
WIN = int(0.150 * FS)
START = 300 * FS
NSAMP = 650000


def detected_beats(path):
    with open(path, encoding="ascii") as f:
        return [int(r["sample"]) for r in csv.DictReader(f)]


def detected_alarms(path):
    eps, open_ = [], {}
    with open(path, encoding="ascii") as f:
        for r in csv.DictReader(f):
            name, on, onset, decided = r["alarm"], int(r["on"]), int(r["onset"]), int(r["decided"])
            if name not in ("TACHY", "BRADY", "PAUSE"):
                continue
            if on:
                open_[name] = (onset, decided)
            elif name in open_:
                s, d = open_.pop(name)
                eps.append((name, s, onset, d))
    for name, (s, d) in open_.items():
        eps.append((name, s, NSAMP, d))
    return eps


def match_beats(ref, det):
    ref = [r for r in ref if r >= START]
    det = sorted(d for d in det if d >= START - WIN)
    used = [False] * len(det)
    tp = 0
    for r in ref:
        i = bisect.bisect_left(det, r - WIN)
        best = None
        while i < len(det) and det[i] <= r + WIN:
            if not used[i] and (best is None or abs(det[i] - r) < abs(det[best] - r)):
                best = i
            i += 1
        if best is not None:
            used[best] = True
            tp += 1
    fp = sum(1 for i, d in enumerate(det) if not used[i] and d >= START)
    fn = len(ref) - tp
    return tp, fp, fn


def score(rec, run):
    ref = alarmref.ref_beats(rec + ".ref.csv")
    det = detected_beats(run + ".beats.csv")
    tp, fp, fn = match_beats(ref, det)
    out = {"beats_ref": len([r for r in ref if r >= START]), "tp": tp, "fp": fp, "fn": fn,
           "se": tp / (tp + fn) if tp + fn else None, "ppv": tp / (tp + fp) if tp + fp else None,
           "alarms": {}}
    refev = [(alarmref.NAMES[a], s, e) for s, e, a in alarmref.run(ref, NSAMP)]
    detev = detected_alarms(run + ".alarms.csv")
    for kind in ("TACHY", "BRADY", "PAUSE"):
        R = [(s, e) for k, s, e in refev if k == kind]
        D = [(s, e, d) for k, s, e, d in detev if k == kind]
        found, lat = 0, []
        for s, e in R:
            hits = [(ds, de, dd) for ds, de, dd in D if ds < max(e, s + 1) and de > s]
            if hits:
                found += 1
                lat.append((min(h[2] for h in hits) - s) / FS)
        false = sum(1 for ds, de, dd in D if not any(ds < max(e, s + 1) and de > s for s, e in R))
        out["alarms"][kind] = {
            "ref": len(R), "found": found, "detected": len(D), "false": false,
            "latency_median_s": round(statistics.median(lat), 3) if lat else None,
            "latency_max_s": round(max(lat), 3) if lat else None}
    return out


def main():
    rec, run = sys.argv[1], sys.argv[2]
    res = score(rec, run)
    if "--json" in sys.argv:
        print(json.dumps(res))
        return
    name = rec.replace("\\", "/").rsplit("/", 1)[-1]
    print(f"record {name}: beats ref={res['beats_ref']} TP={res['tp']} FP={res['fp']} FN={res['fn']} "
          f"Se={100 * res['se']:.2f}% +P={100 * res['ppv']:.2f}%")
    for k, a in res["alarms"].items():
        if a["ref"] or a["detected"]:
            print(f"  {k:5s} ref={a['ref']:3d} found={a['found']:3d} detected={a['detected']:3d} "
                  f"false={a['false']:3d} latency median={a['latency_median_s']}s max={a['latency_max_s']}s")


if __name__ == "__main__":
    main()
