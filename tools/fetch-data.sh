#!/usr/bin/env bash
# Download the four MIT-BIH Arrhythmia Database records used by qnx-vitals,
# verify them against PhysioNet's published SHA-256 sums, and convert them.
# Data licence: Open Data Commons Attribution License v1.0 (see NOTICE).
# Copyright 2026 Selman Altinay
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
raw="$here/data/raw"; rec="$here/data/rec"
base=https://physionet.org/files/mitdb/1.0.0
mkdir -p "$raw" "$rec"
cd "$raw"
curl -sSfL -o SHA256SUMS.txt "$base/SHA256SUMS.txt"
for r in 100 203 209 232; do
  for e in hea dat atr; do
    [ -s "$r.$e" ] || curl -sSfL -o "$r.$e" "$base/$r.$e"
    sum=$(sha256sum "$r.$e" | cut -d' ' -f1)
    grep -q "^$sum $r.$e$" SHA256SUMS.txt || { echo "checksum mismatch: $r.$e" >&2; exit 1; }
  done
  python3 "$here/tools/wfdb2bin.py" "$raw/$r" "$rec"
done
