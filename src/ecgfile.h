/*
 * The .ecg replay file written by tools/wfdb2bin.py.
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef VITALS_ECGFILE_H
#define VITALS_ECGFILE_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char magic[4];       /* "ECG1" */
    uint32_t fs;         /* samples per second */
    uint32_t nsamp;
    int32_t gain_milli;  /* ADC units per mV, x1000 */
    char record[8];
    char lead[8];
} ecg_header_t;

/* Load a whole record (1.3 MB for 30 min at 360 Hz). Returns NULL on error. */
static inline int16_t *ecg_load(const char *path, ecg_header_t *h)
{
    FILE *f = fopen(path, "rb");
    int16_t *s = NULL;
    if (!f)
        return NULL;
    if (fread(h, sizeof(*h), 1, f) == 1 && memcmp(h->magic, "ECG1", 4) == 0 && h->fs > 0) {
        s = malloc(sizeof(int16_t) * h->nsamp);
        if (s && fread(s, sizeof(int16_t), h->nsamp, f) != h->nsamp) {
            free(s);
            s = NULL;
        }
    }
    fclose(f);
    return s;
}

#endif
