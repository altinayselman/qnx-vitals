#!/usr/bin/env python3
"""Reference alarm engine: the same rules as src/alarms.c, applied to a beat
list. Run on the cardiologists' beat annotations it gives the reference
alarms; run on the monitor's detected beats it must reproduce what the
monitor raised (a cross-check of the C implementation).

Copyright 2026 Selman Altinay
SPDX-License-Identifier: Apache-2.0
"""
import csv

BEAT_SYMBOLS = set("NLRBAaJSVrFejnE/fQ?")

# Keep in sync with src/alarms.h
FS = 360
HR_WINDOW = 4          # mean of the last 4 RR intervals
TACHY_ON, TACHY_OFF = 120.0, 115.0
BRADY_ON, BRADY_OFF = 50.0, 53.0
PAUSE_S = 3.0
NAMES = {1: "TACHY", 2: "BRADY", 3: "PAUSE"}


def ref_beats(path):
    with open(path, encoding="ascii") as f:
        return [int(r["sample"]) for r in csv.DictReader(f) if r["symbol"] in BEAT_SYMBOLS]


def run(beats, nsamp):
    """Return a list of (onset_sample, offset_sample, alarm_id)."""
    events, active, rr = [], {}, []
    pause_len = int(round(PAUSE_S * FS))

    def on(aid, s):
        if aid not in active:
            active[aid] = s

    def off(aid, s):
        if aid in active:
            events.append((active.pop(aid), s, aid))

    prev = None
    for b in beats:
        if prev is not None:
            # a pause alarm starts PAUSE_S after the previous beat
            if b - prev > pause_len:
                on(3, prev + pause_len)
            off(3, b)
            rr.append((b - prev) / FS)
            rr = rr[-HR_WINDOW:]
            if len(rr) == HR_WINDOW:
                hr = 60.0 / (sum(rr) / len(rr))
                if hr > TACHY_ON:
                    on(1, b)
                elif hr <= TACHY_OFF:
                    off(1, b)
                if hr < BRADY_ON:
                    on(2, b)
                elif hr >= BRADY_OFF:
                    off(2, b)
        prev = b
    if prev is not None and nsamp - prev > pause_len:
        on(3, prev + pause_len)
    for aid in list(active):
        off(aid, nsamp)
    return sorted(events)


if __name__ == "__main__":
    import sys
    rec = sys.argv[1]
    ev = run(ref_beats(rec + ".ref.csv"), 650000)
    for s, e, a in ev:
        print(f"{NAMES[a]:5s} {s / FS:8.2f}s .. {e / FS:8.2f}s ({(e - s) / FS:.1f}s)")
    print(len(ev), "events")
