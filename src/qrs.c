/*
 * Streaming QRS detector, Pan-Tompkins family, written for a hard per-sample
 * budget: constant work per sample, no allocation, no I/O, no unbounded loop.
 *
 * Pipeline: 5 Hz high-pass -> 15 Hz low-pass -> 5-point derivative -> square
 * -> 150 ms moving-window integration -> adaptive peak thresholds with a
 * 200 ms refractory period and a bounded search-back for missed beats.
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: Apache-2.0
 */
#include "qrs.h"

#include <math.h>
#include <string.h>

#define PI 3.14159265358979323846
#define HIST_MASK (QRS_HIST - 1)

static void biquad(double b[3], double a[3], int highpass, double f0, int fs)
{
    double w0 = 2.0 * PI * f0 / fs, c = cos(w0), alpha = sin(w0) / (2.0 * 0.70710678);
    double a0 = 1.0 + alpha;
    if (highpass) {
        b[0] = (1.0 + c) / 2.0; b[1] = -(1.0 + c); b[2] = (1.0 + c) / 2.0;
    } else {
        b[0] = (1.0 - c) / 2.0; b[1] = 1.0 - c; b[2] = (1.0 - c) / 2.0;
    }
    a[0] = 1.0; a[1] = -2.0 * c / a0; a[2] = (1.0 - alpha) / a0;
    b[0] /= a0; b[1] /= a0; b[2] /= a0;
}

static double run_biquad(const double b[3], const double a[3], double x[2], double y[2], double in)
{
    double out = b[0] * in + b[1] * x[0] + b[2] * x[1] - a[1] * y[0] - a[2] * y[1];
    x[1] = x[0]; x[0] = in;
    y[1] = y[0]; y[0] = out;
    return out;
}

void qrs_init(qrs_t *q, int fs, double *mwi_storage, int mwi_capacity)
{
    memset(q, 0, sizeof(*q));
    q->fs = fs;
    biquad(q->hp_b, q->hp_a, 1, 5.0, fs);
    biquad(q->lp_b, q->lp_a, 0, 15.0, fs);
    q->mwi_len = (int)(0.150 * fs + 0.5);
    if (q->mwi_len > mwi_capacity)
        q->mwi_len = mwi_capacity;
    q->mwi_buf = mwi_storage;
    memset(mwi_storage, 0, sizeof(double) * (size_t)q->mwi_len);
    q->learning = 2 * fs; /* 2 s to learn the initial thresholds */
    q->last_qrs = -(int64_t)fs;
    q->last_beat = -1;
}

/* Place the R peak: largest |band-passed| value in the integration window
 * that produced the MWI peak, minus the band-pass group delay. */
static int64_t place_r(const qrs_t *q, int64_t mwi_peak)
{
    int64_t lo = mwi_peak - q->mwi_len - 10, best = mwi_peak;
    float bestv = -1.0f;
    if (lo < q->n - QRS_HIST + 1)
        lo = q->n - QRS_HIST + 1;
    if (lo < 0)
        lo = 0;
    for (int64_t i = lo; i <= mwi_peak; i++) {
        float v = q->bp_hist[i & HIST_MASK];
        if (v > bestv) {
            bestv = v;
            best = i;
        }
    }
    best -= 4; /* group delay of the two biquads near 10 Hz, measured on record 100 */
    return best < 0 ? 0 : best;
}

static int confirm(qrs_t *q, int64_t idx, double val, int searchback, int64_t *beat_idx)
{
    int64_t r = place_r(q, idx);
    if (searchback)
        q->spki = 0.25 * val + 0.75 * q->spki;
    else
        q->spki = 0.125 * val + 0.875 * q->spki;
    q->thr = q->npki + 0.25 * (q->spki - q->npki);
    if (q->last_beat >= 0) {
        double rr = (double)(r - q->last_beat);
        if (q->rr_avg <= 0.0)
            q->rr_avg = rr;
        else if (rr > 0.5 * q->rr_avg && rr < 2.0 * q->rr_avg)
            q->rr_avg = 0.125 * rr + 0.875 * q->rr_avg;
        else
            q->rr_avg = 0.5 * rr + 0.5 * q->rr_avg; /* rhythm change: adapt faster */
    }
    q->last_qrs = idx;
    q->last_beat = r;
    q->noise_max = 0.0;
    q->beats++;
    *beat_idx = r;
    return 1;
}

int qrs_step(qrs_t *q, int sample, int64_t *beat_idx)
{
    double bp = run_biquad(q->lp_b, q->lp_a, q->lp_x, q->lp_y,
                           run_biquad(q->hp_b, q->hp_a, q->hp_x, q->hp_y, (double)sample));
    double d = (2.0 * bp + q->d_x[0] - q->d_x[2] - 2.0 * q->d_x[3]) / 8.0;
    q->d_x[3] = q->d_x[2]; q->d_x[2] = q->d_x[1]; q->d_x[1] = q->d_x[0]; q->d_x[0] = bp;
    q->bp_hist[q->n & HIST_MASK] = (float)fabs(bp);

    double sq = d * d;
    q->mwi_sum += sq - q->mwi_buf[q->mwi_pos];
    q->mwi_buf[q->mwi_pos] = sq;
    if (++q->mwi_pos == q->mwi_len)
        q->mwi_pos = 0;
    double mwi = q->mwi_sum / q->mwi_len;
    int64_t n = q->n++;
    int refr = (int)(0.200 * q->fs);

    if (q->learning > 0) {
        if (mwi > q->learn_max)
            q->learn_max = mwi;
        q->learn_sum += mwi;
        if (--q->learning == 0) {
            q->spki = q->learn_max / 3.0;
            q->npki = q->learn_sum / (2.0 * 2 * q->fs);
            q->thr = q->npki + 0.25 * (q->spki - q->npki);
        }
        return 0;
    }

    if (q->in_peak) {
        if (mwi > q->peak_val) {
            q->peak_val = mwi;
            q->peak_idx = n;
        } else if (mwi < 0.5 * q->peak_val || n - q->peak_idx > (int64_t)(0.15 * q->fs)) {
            q->in_peak = 0;
            return confirm(q, q->peak_idx, q->peak_val, 0, beat_idx);
        }
        return 0;
    }

    if (mwi > q->thr && n - q->last_qrs > refr) {
        q->in_peak = 1;
        q->peak_val = mwi;
        q->peak_idx = n;
        q->cand_val = 0.0; /* the candidate was this QRS's rising edge */
        return 0;
    }

    /* noise peaks: a local maximum below threshold, confirmed when the MWI
     * falls to half of it; it updates NPKI and is kept for search-back */
    if (n - q->last_qrs > refr) {
        if (mwi > q->cand_val) {
            q->cand_val = mwi;
            q->cand_idx = n;
        } else if (q->cand_val > 0.0 && mwi < 0.5 * q->cand_val) {
            q->npki = 0.125 * q->cand_val + 0.875 * q->npki;
            q->thr = q->npki + 0.25 * (q->spki - q->npki);
            if (q->cand_val > q->noise_max) {
                q->noise_max = q->cand_val;
                q->noise_idx = q->cand_idx;
            }
            q->cand_val = 0.0;
        }
    }

    /* search-back: no beat for 1.66 RR, take the best peak above THR/2 */
    if (q->rr_avg > 0.0 && (double)(n - q->last_qrs) > 1.66 * q->rr_avg &&
        q->noise_max > 0.5 * q->thr && n - q->noise_idx < QRS_HIST - q->mwi_len - 16)
        return confirm(q, q->noise_idx, q->noise_max, 1, beat_idx);
    return 0;
}
