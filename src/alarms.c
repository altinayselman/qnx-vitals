/*
 * Alarm rules (see alarms.h). Constant work per call, no allocation.
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: Apache-2.0
 */
#include "alarms.h"

#include <string.h>

static const char *names[AL_COUNT] = { "NONE", "TACHY", "BRADY", "PAUSE",
                                       "SIGNAL_LOSS", "MONITOR_FAULT" };

const char *alarm_name(int id)
{
    return (id > 0 && id < AL_COUNT) ? names[id] : "?";
}

void alarm_init(alarm_engine_t *ae, int fs)
{
    memset(ae, 0, sizeof(*ae));
    ae->fs = fs;
    ae->prev_beat = -1;
}

static int set(alarm_engine_t *ae, int id, int on, int64_t onset, int64_t now, alarm_event_t *ev)
{
    if (ae->active[id] == on)
        return 0;
    ae->active[id] = on;
    ev->id = id;
    ev->on = on;
    ev->onset = onset;
    ev->decided = now;
    return 1;
}

int alarm_beat(alarm_engine_t *ae, int64_t beat_idx, int64_t now, alarm_event_t *ev)
{
    int n = 0;
    if (ae->prev_beat >= 0 && beat_idx > ae->prev_beat) {
        int64_t pause = (int64_t)(PAUSE_S * ae->fs + 0.5);
        /* a pause shorter than pause + confirmation lag is only known once the
         * closing beat is confirmed: report it late rather than not at all */
        if (beat_idx - ae->prev_beat > pause)
            n += set(ae, AL_PAUSE, 1, ae->prev_beat + pause, now, ev + n);
        n += set(ae, AL_PAUSE, 0, beat_idx, now, ev + n);
        ae->rr[ae->rr_pos] = (double)(beat_idx - ae->prev_beat) / ae->fs;
        ae->rr_pos = (ae->rr_pos + 1) % HR_WINDOW;
        if (ae->nrr < HR_WINDOW)
            ae->nrr++;
        if (ae->nrr == HR_WINDOW) {
            double s = 0.0;
            for (int i = 0; i < HR_WINDOW; i++)
                s += ae->rr[i];
            ae->hr = 60.0 / (s / HR_WINDOW);
            if (ae->hr > TACHY_ON)
                n += set(ae, AL_TACHY, 1, beat_idx, now, ev + n);
            else if (ae->hr <= TACHY_OFF)
                n += set(ae, AL_TACHY, 0, beat_idx, now, ev + n);
            if (ae->hr < BRADY_ON)
                n += set(ae, AL_BRADY, 1, beat_idx, now, ev + n);
            else if (ae->hr >= BRADY_OFF)
                n += set(ae, AL_BRADY, 0, beat_idx, now, ev + n);
        }
    }
    if (beat_idx > ae->prev_beat)
        ae->prev_beat = beat_idx;
    return n;
}

int alarm_tick(alarm_engine_t *ae, int64_t now, alarm_event_t *ev)
{
    int64_t pause = (int64_t)(PAUSE_S * ae->fs + 0.5);
    int64_t lag = (int64_t)(CONFIRM_LAG_S * ae->fs + 0.5);
    /* raise only once no late-confirmed beat can still fall inside the pause */
    if (ae->prev_beat >= 0 && !ae->active[AL_PAUSE] && now - ae->prev_beat >= pause + lag)
        return set(ae, AL_PAUSE, 1, ae->prev_beat + pause, now, ev);
    return 0;
}
