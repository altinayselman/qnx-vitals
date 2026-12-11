/*
 * Streaming QRS detector (Pan-Tompkins family) for 360 Hz single-lead ECG.
 * Portable C99: the same file builds for QNX 8.0 and for a Linux host test.
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef VITALS_QRS_H
#define VITALS_QRS_H

#include <stdint.h>

#define QRS_HIST 512 /* band-passed history, power of two, > 1 s at 360 Hz */

typedef struct {
    int fs;
    /* two biquads: high-pass 5 Hz then low-pass 15 Hz (RBJ, Q = 0.7071) */
    double hp_b[3], hp_a[3], lp_b[3], lp_a[3];
    double hp_x[2], hp_y[2], lp_x[2], lp_y[2];
    double d_x[4];          /* derivative delay line */
    double *mwi_buf;        /* moving-window integration ring */
    double mwi_sum;
    int mwi_len, mwi_pos;
    float bp_hist[QRS_HIST];/* |band-passed| history for R-peak placement */
    int64_t n;              /* samples consumed */
    /* adaptive thresholds */
    double spki, npki, thr;
    double learn_max, learn_sum;
    int learning;
    /* peak search state */
    int in_peak;
    double peak_val;
    int64_t peak_idx;
    double cand_val;         /* pending sub-threshold local maximum */
    int64_t cand_idx;
    double noise_max;        /* highest sub-threshold peak since last QRS */
    int64_t noise_idx;
    int64_t last_qrs;        /* sample index of last confirmed MWI peak */
    int64_t last_beat;       /* sample index of last R peak */
    double rr_avg;           /* running RR average, samples */
    int64_t beats;
} qrs_t;

/* Initialise for sampling rate fs; the MWI buffer must hold fs*0.15 doubles. */
void qrs_init(qrs_t *q, int fs, double *mwi_storage, int mwi_capacity);

/*
 * Feed one sample (ADC units, zero removed). Returns 1 when a beat is
 * confirmed by this sample and stores its R-peak sample index in *beat_idx
 * (always earlier than the current sample: the detector needs look-ahead).
 */
int qrs_step(qrs_t *q, int sample, int64_t *beat_idx);

#endif
