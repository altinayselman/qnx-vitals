/*
 * Alarm rules, evaluated in sample time so that a replayed record gives the
 * same decisions on every run. Mirrored by tools/alarmref.py.
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef VITALS_ALARMS_H
#define VITALS_ALARMS_H

#include <stdint.h>

enum { AL_NONE = 0, AL_TACHY = 1, AL_BRADY = 2, AL_PAUSE = 3,
       AL_SIGNAL_LOSS = 4, AL_MONITOR_FAULT = 5, AL_COUNT = 6 };

#define HR_WINDOW 4        /* HR = 60 / mean of the last 4 RR intervals */
#define TACHY_ON 120.0
#define TACHY_OFF 115.0
#define BRADY_ON 50.0
#define BRADY_OFF 53.0
#define PAUSE_S 3.0
#define CONFIRM_LAG_S 0.30 /* worst-case beat confirmation lag of src/qrs.c */

typedef struct {
    int id;           /* AL_* */
    int on;           /* 1 = raised, 0 = cleared */
    int64_t onset;    /* clinical onset/offset, sample index */
    int64_t decided;  /* sample index being processed when decided */
} alarm_event_t;

typedef struct {
    int fs;
    double rr[HR_WINDOW];
    int nrr, rr_pos;
    int64_t prev_beat;
    double hr;        /* bpm, 0 until HR_WINDOW intervals are known */
    int active[AL_COUNT];
} alarm_engine_t;

void alarm_init(alarm_engine_t *ae, int fs);
/* A confirmed beat at sample beat_idx, decided while processing sample now.
 * Writes up to 4 events into ev, returns how many. */
int alarm_beat(alarm_engine_t *ae, int64_t beat_idx, int64_t now, alarm_event_t *ev);
/* Time passing: called once per processed sample (cheap). */
int alarm_tick(alarm_engine_t *ae, int64_t now, alarm_event_t *ev);
const char *alarm_name(int id);

#endif
