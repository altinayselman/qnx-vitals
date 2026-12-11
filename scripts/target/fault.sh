#!/bin/sh
# Fault injection on the QNX target, record 232, 120 s:
#   at 40 s the ECG source freezes for 2 s   -> monitor must raise SIGNAL_LOSS
#   at 75 s the monitor itself freezes for 2 s -> supervisor must raise MONITOR_FAULT
# Each injection is time-stamped on CLOCK_MONOTONIC (./stamp), the clock all
# logs use, so the detection latency is measured, not estimated.
# Copyright 2026 Selman Altinay
# SPDX-License-Identifier: Apache-2.0
cd "${VITALS_DIR:-/data/vitals}" || exit 1
out=run/fault_232
./vitals_supervisor -o $out > $out.supervisor.txt 2>&1 &
sup=$!
sleep 0.3
./vitals_monitor -o $out > $out.monitor.txt 2>&1 &
mon=$!
sleep 0.5
echo "run fault_232: record 232, monitor [], load [], replay [-d 120], faults: replay STOP 40-42 s, monitor STOP 75-77 s" > $out.meta.txt
./ecg_replay -d 120 rec/232.ecg 2> $out.replay.txt &
rep=$!
: > $out.inject.txt
sleep 40
./stamp replay_stop >> $out.inject.txt; kill -STOP $rep
sleep 2
./stamp replay_cont >> $out.inject.txt; kill -CONT $rep
sleep 33
./stamp monitor_stop >> $out.inject.txt; kill -STOP $mon
sleep 2
./stamp monitor_cont >> $out.inject.txt; kill -CONT $mon
wait $rep
wait $mon
sleep 0.5
kill $sup; wait $sup
cat $out.inject.txt $out.supervisor.txt $out.monitor.txt
