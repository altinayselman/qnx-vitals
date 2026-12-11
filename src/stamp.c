/*
 * stamp: print CLOCK_MONOTONIC in nanoseconds (the clock every qnx-vitals log
 * uses), so test scripts can time-stamp fault injections on the same clock.
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: Apache-2.0
 */
#include <inttypes.h>
#include <stdio.h>

#include "proto.h"

int main(int argc, char **argv)
{
    printf("%" PRIu64 "%s%s\n", now_ns(), argc > 1 ? " " : "", argc > 1 ? argv[1] : "");
    return 0;
}
