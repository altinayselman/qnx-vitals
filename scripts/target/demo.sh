#!/bin/sh
# The three scenes of the demo video, on the QNX target. Each scene is a real
# run; nothing on screen is simulated.
# Copyright 2026 Selman Altinay
# SPDX-License-Identifier: MIT
# Usage: demo.sh pause|load-fixed|load-inherit|fault
cd "${VITALS_DIR:-/data/vitals}" || exit 1
ann=/dev/shmem/vitals_annunciator.txt
scene="$1"
begin_scene() { # $1 = monitor options
  ./vitals_supervisor -o run/demo > $ann 2>&1 &
  sup=$!; sleep 0.3
  ./vitals_monitor $1 -o run/demo > run/demo.monitor.txt 2>&1 &
  mon=$!; sleep 0.5
}
end_scene() {
  wait $rep 2>/dev/null; wait $mon 2>/dev/null; sleep 0.3
  kill $sup 2>/dev/null; wait $sup 2>/dev/null
  [ -n "$hog" ] && kill $hog 2>/dev/null
}
hog=""
case "$scene" in
pause)   # record 232 around a 4.2 s pause (sick sinus syndrome)
  begin_scene ""
  ./ecg_replay -s 944 -d 24 rec/232.ecg 2>/dev/null & rep=$!
  ./vitals_view -n 115 -a $ann
  end_scene ;;
load-fixed|load-inherit)  # record 203, four busy threads at priority 10
  [ "$scene" = load-fixed ] && opt="-F" || opt=""
  begin_scene "$opt"
  ./cpu_hog -n 4 -p 10 2>/dev/null & hog=$!
  ./ecg_replay -s 300 -d 16 rec/203.ecg 2>/dev/null & rep=$!
  ./vitals_view -a $ann & view=$!
  wait $rep; wait $view
  end_scene
  echo; tail -1 run/demo.monitor.txt ;;
fault)   # freeze the monitor for 1.5 s; the supervisor must notice
  ./vitals_supervisor -o run/demo &
  sup=$!; sleep 0.3
  ./vitals_monitor -o run/demo > run/demo.monitor.txt 2>&1 &
  mon=$!; sleep 0.5
  ./ecg_replay -s 944 -d 12 rec/232.ecg 2>/dev/null & rep=$!
  sleep 4
  echo "\033[1m[demo] kill -STOP vitals_monitor  (simulated hang of the monitoring process)\033[0m"
  kill -STOP $mon
  sleep 1.5
  echo "\033[1m[demo] kill -CONT vitals_monitor\033[0m"
  kill -CONT $mon
  wait $rep; wait $mon; sleep 0.3
  kill $sup 2>/dev/null; wait $sup 2>/dev/null ;;
*) echo "usage: $0 pause|load-fixed|load-inherit|fault"; exit 2 ;;
esac
