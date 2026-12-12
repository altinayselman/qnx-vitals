#!/usr/bin/env python3
"""Figures for the README and the video, drawn from real run logs.

Copyright 2026 Selman Altinay
SPDX-License-Identifier: MIT

Usage:
  plot.py ecg <rec-prefix> <run-prefix> <t0_s> <t1_s> <out.png>
      ECG with the reference beats, the detected beats and the alarms
  plot.py resp <out.png> <label>=<frames.csv> [...]
      response-time distribution per run, deadline marked
"""
import csv
import struct
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

sys.path.insert(0, __file__.rsplit("tools", 1)[0] + "tools")
import alarmref  # noqa: E402

BLUE, ORANGE, AQUA, CRIT, TEXT2 = "#257de0", "#f47230", "#00b894", "#dc3c3d", "#666666"
plt.rcParams.update({"font.size": 10, "axes.edgecolor": "#bbbbbb", "axes.labelcolor": "#191919",
                     "xtick.color": TEXT2, "ytick.color": TEXT2, "axes.spines.top": False,
                     "axes.spines.right": False})


def load_ecg(path):
    data = open(path, "rb").read()
    fs, n, gain = struct.unpack("<IIi", data[4:16])
    x = struct.unpack("<%dh" % n, data[32:32 + 2 * n])
    return fs, gain / 1000.0, x


def ecg(rec, run, t0, t1, out):
    fs, gain, x = load_ecg(rec + ".ecg")
    a, b = int(t0 * fs), int(t1 * fs)
    t = [i / fs for i in range(a, b)]
    mv = [x[i] / gain for i in range(a, b)]
    ref = [s for s in alarmref.ref_beats(rec + ".ref.csv") if a <= s < b]
    with open(run + ".beats.csv", encoding="ascii") as f:
        det = [(int(r["sample"]), int(r["decided"])) for r in csv.DictReader(f) if a <= int(r["sample"]) < b]
    spans, opened = [], {}
    with open(run + ".alarms.csv", encoding="ascii") as f:
        for r in csv.DictReader(f):
            k, on, onset, dec = r["alarm"], r["on"] == "1", int(r["onset"]), int(r["decided"])
            if on:
                opened[k] = (onset, dec)
            elif k in opened:
                s, d = opened.pop(k)
                if onset > a and s < b:
                    spans.append((k, s, onset, d))
    fig, ax = plt.subplots(figsize=(10, 3.8), dpi=150)
    for i, (k, s, e, d) in enumerate(spans):
        ax.axvspan(max(s, a) / fs, min(e, b) / fs, color=CRIT if k == "PAUSE" else ORANGE, alpha=0.12, lw=0)
        ax.axvline(d / fs, color=CRIT if k == "PAUSE" else ORANGE, lw=1.5, ls="--")
        ax.text(d / fs + 0.08, 0.98 - 0.16 * (i % 2), f"{k} raised {(d - s) / fs:.2f} s after onset",
                transform=ax.get_xaxis_transform(), va="top", fontsize=9, color="#191919")
    ax.plot(t, mv, color=BLUE, lw=1.0)
    lo = min(mv)
    ax.plot([s / fs for s in ref], [lo - 0.25] * len(ref), "|", color=TEXT2, ms=10, mew=1.5,
            label="reference beats (MIT-BIH annotation)")
    ax.plot([s / fs for s, _ in det], [lo - 0.5] * len(det), "^", color=AQUA, ms=7,
            label="beats detected on QNX")
    ax.set_xlabel("record time (s)")
    ax.set_ylabel("ECG (mV)")
    ax.set_xlim(t0, t1)
    ax.legend(loc="upper left", bbox_to_anchor=(0, -0.2), frameon=False, fontsize=8, ncol=2)
    name = rec.replace(chr(92), "/").rsplit("/", 1)[-1]
    gaps = [(e - s) / fs + alarmref.PAUSE_S for k, s, e, _ in spans if k == "PAUSE"]
    what = f"a {max(gaps):.1f} s pause" if gaps else "alarms"
    ax.set_title(f"Record {name}: {what}, replayed in real time on QNX", loc="left", fontsize=11)
    fig.tight_layout()
    fig.savefig(out)


def resp(out, specs):
    fig, ax = plt.subplots(figsize=(8, 3.6), dpi=150)
    colors = [AQUA, BLUE, ORANGE]
    for (label, path), col in zip(specs, colors):
        with open(path, encoding="ascii") as f:
            v = sorted(int(r["resp_us"]) for r in csv.DictReader(f))
        n = len(v)
        miss = sum(1 for x in v if x >= 5000)
        ys = [1 - (i + 1) / n for i in range(n)]
        ax.step([max(x, 1) for x in v], [max(y, 0.5 / n) for y in ys], color=col, lw=2,
                label=f"{label}: max {v[-1] / 1000:.1f} ms, {miss} of {n} late")
    ax.axvline(5000, color=CRIT, lw=1.5, ls="--")
    ax.text(5200, 0.5, "5 ms deadline", color="#191919", fontsize=9)
    ax.set_xscale("log")
    ax.set_yscale("log")
    ax.set_xlabel("response time: frame due -> processed (us, log)")
    ax.set_ylabel("share of frames slower")
    ax.legend(loc="lower left", frameon=False, fontsize=8)
    ax.set_title("Record 203, 10 min each: under load only the channel priority rule differs", loc="left", fontsize=11)
    fig.tight_layout()
    fig.savefig(out)


if __name__ == "__main__":
    if sys.argv[1] == "ecg":
        ecg(sys.argv[2], sys.argv[3], float(sys.argv[4]), float(sys.argv[5]), sys.argv[6])
    else:
        resp(sys.argv[2], [s.split("=", 1) for s in sys.argv[3:]])
