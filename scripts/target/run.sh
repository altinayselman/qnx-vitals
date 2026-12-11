#!/bin/sh
# One real-time run on the QNX target: supervisor + monitor + replay, with an
# optional CPU load. Logs go to run/<tag>.*
# Copyright 2026 Selman Altinay
# SPDX-License-Identifier: Apache-2.0
#
# Usage: run.sh <record> <tag> [ecg_replay options]
#   MON="-F -w 10"   extra vitals_monitor options (here: fixed-priority channel)
#   HOG="-n 4 -p 10" start cpu_hog with these options for the whole run
cd "${VITALS_DIR:-/data/vitals}" || exit 1
rec="$1"; tag="$2"; shift 2
out="run/$tag"
mkdir -p run
./vitals_supervisor -o "$out" > "$out.supervisor.txt" 2>&1 &
sup=$!
sleep 0.3
./vitals_monitor $MON -o "$out" > "$out.monitor.txt" 2>&1 &
mon=$!
sleep 0.5
hog=""
if [ -n "$HOG" ]; then ./cpu_hog $HOG 2> "$out.hog.txt" & hog=$!; sleep 0.5; fi
echo "run $tag: record $rec, monitor [$MON], load [$HOG], replay [$*]" | tee "$out.meta.txt"
./ecg_replay "$@" "rec/$rec.ecg" 2> "$out.replay.txt"
wait $mon
[ -n "$hog" ] && kill $hog
sleep 0.5
kill $sup 2>/dev/null
wait $sup 2>/dev/null
cat "$out.replay.txt" "$out.monitor.txt"
