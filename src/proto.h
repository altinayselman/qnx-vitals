/*
 * Messages and pulses shared by the qnx-vitals processes.
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef VITALS_PROTO_H
#define VITALS_PROTO_H

#include <stdint.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <time.h>

#define SUPERVISOR_NAME "vitals_supervisor" /* name_attach() of the supervisor */
#define CHANNEL_PATH "/dev/vitals/channel"  /* "pid chid" of the monitor's RT channel */

#define FRAME_MAX_SAMPLES 16

/* message types: above the resource-manager range */
enum { MSG_FRAME = _IO_MAX + 1, MSG_END };

typedef struct {
    uint16_t type;       /* MSG_FRAME / MSG_END */
    uint16_t nsamp;
    uint32_t seq;        /* frame number, 0.. */
    int64_t first;       /* sample index of s[0] */
    uint64_t release_ns; /* when this frame was due (CLOCK_MONOTONIC) */
    uint64_t sent_ns;    /* when the replay actually sent it */
    int16_t s[FRAME_MAX_SAMPLES];
} frame_msg_t;

typedef struct {
    uint32_t frames;     /* frames the replay sent */
    uint32_t late_wakes; /* replay timer wake-ups later than one period */
} end_msg_t;

/* pulse codes */
enum {
    CODE_TICK = _PULSE_CODE_MINAVAIL,  /* monitor: 20 ms housekeeping timer */
    CODE_REPLAY_TICK,                  /* replay: frame timer */
    CODE_HEARTBEAT,                    /* monitor -> supervisor, every 100 ms */
    CODE_ALARM,                        /* monitor -> supervisor, value = alarm_pulse() */
    CODE_SUP_TICK,                     /* supervisor: 50 ms watchdog timer */
    CODE_BYE                           /* monitor -> supervisor: run finished */
};

/* alarm pulse value: bits 0-7 alarm id, bit 8 on/off, bits 9-30 sequence */
static inline long alarm_pulse(int id, int on, unsigned seq)
{
    return (long)((id & 0xff) | ((on & 1) << 8) | ((seq & 0x3fffff) << 9));
}

static inline uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

#endif
