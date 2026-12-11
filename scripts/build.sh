#!/usr/bin/env bash
# Cross-compile qnx-vitals for QNX 8.0 with the SDP's qcc (GCC 12).
# Copyright 2026 Selman Altinay
# SPDX-License-Identifier: Apache-2.0
#
# Prerequisite: the QNX SDP 8.0 environment (QNX_HOST, QNX_TARGET, qcc on
# PATH): `source ~/qnx800/qnxsdp-env.sh` on Linux, qnxsdp-env.bat on Windows.
# Usage: scripts/build.sh [x86_64|aarch64le] [out-dir]
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
arch="${1:-x86_64}"
out="${2:-$here/build/$arch}"
: "${QNX_TARGET:?source qnxsdp-env first}"
case "$arch" in
  x86_64) v=gcc_ntox86_64 ;;
  aarch64le) v=gcc_ntoaarch64le ;;
  *) echo "unknown arch $arch" >&2; exit 1 ;;
esac
mkdir -p "$out"
cflags=(-V"$v" -O2 -std=gnu11 -Wall -Wextra -Werror -D_QNX_SOURCE -I"$here/src")
src="$here/src"
qcc "${cflags[@]}" -o "$out/vitals_monitor"    "$src/vitals_monitor.c" "$src/qrs.c" "$src/alarms.c" -lm
qcc "${cflags[@]}" -o "$out/vitals_offline"    "$src/vitals_offline.c" "$src/qrs.c" "$src/alarms.c" -lm
qcc "${cflags[@]}" -o "$out/ecg_replay"        "$src/ecg_replay.c"
qcc "${cflags[@]}" -o "$out/vitals_supervisor" "$src/vitals_supervisor.c" "$src/alarms.c"
qcc "${cflags[@]}" -o "$out/vitals_view"       "$src/vitals_view.c"
qcc "${cflags[@]}" -o "$out/cpu_hog"           "$src/cpu_hog.c"
qcc "${cflags[@]}" -o "$out/stamp"             "$src/stamp.c"
ls -l "$out"
