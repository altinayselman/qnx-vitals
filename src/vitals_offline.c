/*
 * vitals_offline: run the detector and the alarm rules over a whole record as
 * fast as possible. Used to score the algorithm against the cardiologists'
 * annotations, and to prove that the real-time monitor on QNX reaches exactly
 * the same decisions as this offline pass (same code, same inputs).
 *
 * Usage: vitals_offline <record.ecg> <out-prefix>
 *   writes <out-prefix>.beats.csv and <out-prefix>.alarms.csv
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: Apache-2.0
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "alarms.h"
#include "ecgfile.h"
#include "qrs.h"

int main(int argc, char **argv)
{
    ecg_header_t h;
    char path[512];
    if (argc != 3) {
        fprintf(stderr, "usage: %s <record.ecg> <out-prefix>\n", argv[0]);
        return 2;
    }
    int16_t *x = ecg_load(argv[1], &h);
    if (!x) {
        fprintf(stderr, "cannot load %s\n", argv[1]);
        return 1;
    }
    snprintf(path, sizeof(path), "%s.beats.csv", argv[2]);
    FILE *fb = fopen(path, "w");
    snprintf(path, sizeof(path), "%s.alarms.csv", argv[2]);
    FILE *fa = fopen(path, "w");
    if (!fb || !fa)
        return 1;
    fprintf(fb, "sample,decided\n");
    fprintf(fa, "alarm,on,onset,decided\n");

    static double mwi[256];
    qrs_t q;
    alarm_engine_t ae;
    alarm_event_t ev[8];
    qrs_init(&q, (int)h.fs, mwi, 256);
    alarm_init(&ae, (int)h.fs);
    long nev = 0;
    for (uint32_t i = 0; i < h.nsamp; i++) {
        int64_t b;
        int n = 0;
        if (qrs_step(&q, x[i], &b)) {
            fprintf(fb, "%" PRId64 ",%u\n", b, i);
            n = alarm_beat(&ae, b, i, ev);
        }
        n += alarm_tick(&ae, i, ev + n);
        for (int k = 0; k < n; k++, nev++)
            fprintf(fa, "%s,%d,%" PRId64 ",%" PRId64 "\n", alarm_name(ev[k].id), ev[k].on,
                    ev[k].onset, ev[k].decided);
    }
    fclose(fb);
    fclose(fa);
    printf("%.8s: %u samples, %" PRId64 " beats, %ld alarm transitions\n", h.record, h.nsamp,
           q.beats, nev);
    free(x);
    return 0;
}
