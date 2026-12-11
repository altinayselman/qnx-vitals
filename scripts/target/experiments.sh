#!/bin/sh
# All real-time experiments in results/, in the order they were run.
# Copyright 2026 Selman Altinay
# SPDX-License-Identifier: Apache-2.0
cd "${VITALS_DIR:-/data/vitals}" || exit 1
# 1. four whole records (2 h of ECG) in real time, no load
for r in 232 100 209 203; do ./run.sh $r rt_$r; done
# 2. priority A/B under load: 10 min of record 203, four busy threads at priority 10
./run.sh 203 ab_noload_203 -d 600
HOG="-n 4 -p 10" ./run.sh 203 ab_inherit_203 -d 600
HOG="-n 4 -p 10" MON="-F" ./run.sh 203 ab_fixed_203 -d 600
# 3. fault injection
./fault.sh
