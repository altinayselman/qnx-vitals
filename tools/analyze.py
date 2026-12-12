#!/usr/bin/env python3
"""Summarise qnx-vitals runs pulled from the QNX target.

Copyright 2026 Selman Altinay
SPDX-License-Identifier: MIT

Usage: analyze.py <run-dir> <rec-dir> <offline-dir> <out.json> <tag> [<tag> ...]

For each run tag (files <run-dir>/<tag>.frames.csv, .beats.csv, .alarms.csv,
.annunciated.csv, .monitor.txt) it reports:
  - response time (frame due -> processed) percentiles and deadline misses
  - whether the beats and alarm decisions equal the offline pass of the same
    record (determinism: same input, same decisions, whatever the timing)
  - beat accuracy and alarm agreement against the MIT-BIH reference
  - alarm path latency: monitor decision -> supervisor annunciation
The record of a tag is the number after the last underscore (rt_232 -> 232).
"""
import csv
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import score  # noqa: E402

DEADLINE_US = 5000


def pct(sorted_vals, p):
    if not sorted_vals:
        return None
    i = min(len(sorted_vals) - 1, int(round(p / 100.0 * (len(sorted_vals) - 1))))
    return sorted_vals[i]


def rows(path):
    with open(path, encoding="ascii") as f:
        return list(csv.DictReader(f))


def decisions(path):
    """beats or alarms as comparable tuples (drop wall-clock columns)."""
    out = []
    for r in rows(path):
        if "alarm" in r:
            if r["alarm"] in ("TACHY", "BRADY", "PAUSE"):
                out.append((r["alarm"], r["on"], r["onset"], r["decided"]))
        else:
            out.append((r["sample"], r["decided"]))
    return out


def analyse(run_dir, rec_dir, off_dir, tag):
    rec = re.findall(r"(\d+)", tag)[-1]
    base = os.path.join(run_dir, tag)
    res = {"tag": tag, "record": rec}
    fr = rows(base + ".frames.csv")
    resp = sorted(int(r["resp_us"]) for r in fr)
    work = sorted(int(r["work_us"]) for r in fr)
    res["frames"] = len(resp)
    res["resp_us"] = {"p50": pct(resp, 50), "p99": pct(resp, 99), "p99.9": pct(resp, 99.9), "max": resp[-1] if resp else None,
                      "mean": round(sum(resp) / len(resp), 1) if resp else None}
    res["work_us"] = {"p50": pct(work, 50), "p99": pct(work, 99), "max": work[-1] if work else None}
    res["misses"] = sum(1 for v in resp if v >= DEADLINE_US)  # resp_us is truncated to whole us; the monitor counts > 5000.000 us
    res["miss_pct"] = round(100.0 * res["misses"] / len(resp), 3) if resp else None
    txt = open(base + ".monitor.txt", encoding="ascii", errors="replace").read()
    res["mode"] = "fixed" if "FIXED" in txt else "inherit"
    meta = base + ".meta.txt"
    res["load"] = os.path.exists(meta) and "load []" not in open(meta, encoding="ascii").read()
    m = re.search(r"\((?:replay sent) (\d+), missed timer ticks (\d+)\)", txt)
    if m:
        res["replay_frames"], res["late_pulses"] = int(m.group(1)), int(m.group(2))
    # determinism against the offline pass (only meaningful for full-record runs)
    off = os.path.join(off_dir, "off_" + rec)
    if os.path.exists(off + ".beats.csv"):
        b_rt, b_off = decisions(base + ".beats.csv"), decisions(off + ".beats.csv")
        a_rt, a_off = decisions(base + ".alarms.csv"), decisions(off + ".alarms.csv")
        res["identical_to_offline"] = {"beats": b_rt == b_off, "alarms": a_rt == a_off,
                                       "beats_rt": len(b_rt), "beats_offline": len(b_off),
                                       "prefix_match": b_rt == b_off[:len(b_rt)] and a_rt == a_off[:len(a_rt)]}
    # accuracy against the reference (full records only)
    if len(resp) > 300000:
        res["score"] = score.score(os.path.join(rec_dir, rec), base)
    # alarm path latency, joined on the pulse sequence number
    ann = {}
    if os.path.exists(base + ".annunciated.csv"):
        for r in rows(base + ".annunciated.csv"):
            if r["alarm"] != "MONITOR_FAULT":
                ann.setdefault(int(r["seq"]), int(r["t_ns"]))
    lat, due = [], []
    for r in rows(base + ".alarms.csv"):
        s = int(r["seq"])
        if s in ann:
            lat.append((ann[s] - int(r["t_decided_ns"])) / 1000.0)
        due.append((int(r["t_decided_ns"]) - int(r["t_due_ns"])) / 1000.0)
    lat.sort()
    due.sort()
    res["alarms_sent"] = len(due)
    res["alarms_annunciated"] = len(lat)
    res["decide_to_annunciate_us"] = {"p50": pct(lat, 50), "max": lat[-1] if lat else None}
    res["due_to_decide_us"] = {"p50": pct(due, 50), "max": due[-1] if due else None}
    # fault injection: detection latency on the shared CLOCK_MONOTONIC
    inj = base + ".inject.txt"
    if os.path.exists(inj):
        st = {k: int(v) for v, k in (ln.split() for ln in open(inj, encoding="ascii") if ln.strip())}
        al = rows(base + ".alarms.csv")
        sl = [int(r["t_decided_ns"]) for r in al if r["alarm"] == "SIGNAL_LOSS" and r["on"] == "1"
              and int(r["t_decided_ns"]) > st["replay_stop"]]
        an = rows(base + ".annunciated.csv")
        mf = [int(r["t_ns"]) for r in an if r["alarm"] == "MONITOR_FAULT" and r["on"] == "1"
              and int(r["t_ns"]) > st["monitor_stop"]]
        res["fault"] = {
            "signal_loss_after_ms": round((sl[0] - st["replay_stop"]) / 1e6, 1) if sl else None,
            "monitor_fault_after_ms": round((mf[0] - st["monitor_stop"]) / 1e6, 1) if mf else None,
            "signal_loss_raised": len(sl), "monitor_fault_raised": len(mf)}
    return res


def main():
    run_dir, rec_dir, off_dir, out = sys.argv[1:5]
    results = [analyse(run_dir, rec_dir, off_dir, t) for t in sys.argv[5:]]
    with open(out, "w", encoding="ascii", newline="\n") as f:
        json.dump(results, f, indent=1)
    for r in results:
        print(f"{r['tag']:14s} {r['mode']:7s} load={'yes' if r['load'] else 'no ':3s} frames={r['frames']:6d} "
              f"resp p50={r['resp_us']['p50']} p99.9={r['resp_us']['p99.9']} max={r['resp_us']['max']} us "
              f"misses={r['misses']} ({r['miss_pct']}%) "
              f"same-as-offline full={r.get('identical_to_offline', {}).get('beats')}/{r.get('identical_to_offline', {}).get('alarms')} "
              f"prefix={r.get('identical_to_offline', {}).get('prefix_match')} "
              f"ann p50={r['decide_to_annunciate_us']['p50']}us max={r['decide_to_annunciate_us']['max']}us "
              f"({r['alarms_annunciated']}/{r['alarms_sent']})")


if __name__ == "__main__":
    main()
