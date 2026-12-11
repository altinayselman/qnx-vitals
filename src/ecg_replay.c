/*
 * ecg_replay: plays a recorded ECG into the monitor at the speed it was
 * recorded, the way an acquisition front-end would deliver it.
 *
 * A QNX timer delivers a pulse every period (default 5 ms). On each pulse the
 * samples that have become due (360 Hz -> 1 or 2 per 5 ms) are sent to the
 * monitor with MsgSend(). The frame carries the instant it was due, so the
 * monitor can measure its response time against a deadline.
 *
 * Usage: ecg_replay [-p prio] [-T period_us] [-s start_s] [-d duration_s] record.ecg
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <unistd.h>

#include "ecgfile.h"
#include "proto.h"

static int connect_monitor(void)
{
    char buf[64] = {0};
    int pid, chid;
    for (int tries = 0; tries < 50; tries++) {
        int fd = open(CHANNEL_PATH, O_RDONLY);
        if (fd >= 0) {
            ssize_t n = read(fd, buf, sizeof(buf) - 1);
            close(fd);
            if (n > 0 && sscanf(buf, "%d %d", &pid, &chid) == 2)
                return ConnectAttach(0, pid, chid, _NTO_SIDE_CHANNEL, 0);
        }
        usleep(100000);
    }
    errno = ENOENT;
    return -1;
}

int main(int argc, char **argv)
{
    int prio = 40, opt;
    long period_us = 5000;
    double start_s = 0.0, dur_s = 0.0;
    while ((opt = getopt(argc, argv, "p:T:s:d:")) != -1) {
        switch (opt) {
        case 'p': prio = atoi(optarg); break;
        case 'T': period_us = atol(optarg); break;
        case 's': start_s = atof(optarg); break;
        case 'd': dur_s = atof(optarg); break;
        default:
            fprintf(stderr, "usage: %s [-p prio] [-T period_us] [-s start_s] [-d dur_s] rec.ecg\n",
                    argv[0]);
            return 2;
        }
    }
    if (optind >= argc)
        return 2;

    ecg_header_t h;
    int16_t *x = ecg_load(argv[optind], &h);
    if (!x) {
        fprintf(stderr, "ecg_replay: cannot load %s\n", argv[optind]);
        return 1;
    }
    int64_t first = (int64_t)(start_s * h.fs), last = h.nsamp;
    if (dur_s > 0 && first + (int64_t)(dur_s * h.fs) < last)
        last = first + (int64_t)(dur_s * h.fs);

    struct sched_param sp = { .sched_priority = prio };
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0)
        fprintf(stderr, "ecg_replay: cannot set priority %d\n", prio);

    int mon = connect_monitor();
    if (mon == -1) {
        perror("ecg_replay: monitor not found");
        return 1;
    }

    /* the frame timer: a periodic pulse on a private channel */
    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    int self = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self, prio, CODE_REPLAY_TICK, 0);
    timer_t tid;
    if (chid == -1 || self == -1 || timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) {
        perror("ecg_replay: timer");
        return 1;
    }
    /* QNX fires timers on clock ticks: make the period a whole number of
     * ticks, or the expiries drift through the period */
    struct _clockperiod cp;
    ClockPeriod(CLOCK_REALTIME, NULL, &cp, 0);
    uint64_t tick = cp.nsec ? cp.nsec : 1000000u;
    uint64_t period_ns = ((uint64_t)period_us * 1000u + tick / 2) / tick * tick;
    if (period_ns == 0)
        period_ns = tick;
    uint64_t t0 = now_ns() + 20000000ull;
    struct itimerspec its = {
        .it_value = { (time_t)(t0 / 1000000000ull), (long)(t0 % 1000000000ull) },
        .it_interval = { (time_t)(period_ns / 1000000000ull), (long)(period_ns % 1000000000ull) },
    };
    timer_settime(tid, TIMER_ABSTIME, &its, NULL);

    fprintf(stderr, "ecg_replay: record %.8s lead %.8s, %.1f s from %.1f s, %u Hz, frame every %.3f us "
            "(clock tick %.3f us), prio %d\n", h.record, h.lead, (double)(last - first) / h.fs, start_s, h.fs,
            period_ns / 1000.0, tick / 1000.0, prio);

    frame_msg_t f;
    struct _pulse pulse;
    uint64_t wake_n = 0, t_prev = 0, iv_max = 0, iv_min = UINT64_MAX;
    uint32_t seq = 0, late = 0;
    int64_t next = first;
    while (next < last) {
        if (MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL) == -1)
            continue;
        uint64_t t = now_ns();
        if (wake_n == 0)
            t0 = t; /* the first expiry starts the record clock */
        /* The frame is released when its timer pulse arrives. Under KVM the
         * guest's tick source and CLOCK_MONOTONIC drift apart (measured: about
         * 0.2 %), so the pulses only pace the loop; WHICH samples are due is
         * computed from CLOCK_MONOTONIC, keeping the replay at true speed. */
        if (wake_n > 0) {
            uint64_t iv = t - t_prev;
            if (iv > iv_max) iv_max = iv;
            if (iv < iv_min) iv_min = iv;
            if (iv > period_ns + period_ns / 2)
                late++;
        }
        t_prev = t;
        wake_n++;
        uint64_t release = t;
        int64_t due = first + (int64_t)((t - t0) / 1000u * h.fs / 1000000ull) + 1;
        if (due > last)
            due = last;
        while (next < due) {
            int n = (int)(due - next);
            if (n > FRAME_MAX_SAMPLES)
                n = FRAME_MAX_SAMPLES;
            f.type = MSG_FRAME;
            f.nsamp = (uint16_t)n;
            f.seq = seq++;
            f.first = next;
            f.release_ns = release;
            memcpy(f.s, x + next, sizeof(int16_t) * (size_t)n);
            f.sent_ns = now_ns();
            if (MsgSend(mon, &f, sizeof(f), NULL, 0) == -1) {
                perror("ecg_replay: MsgSend");
                return 1;
            }
            next += n;
        }
    }
    timer_delete(tid);
    struct { uint16_t type; uint16_t pad; end_msg_t e; } end = { MSG_END, 0, { seq, late } };
    MsgSend(mon, &end, sizeof(end), NULL, 0);
    fprintf(stderr, "ecg_replay: %u frames, %" PRIu64 " timer pulses, pulse interval min %.1f us max %.1f us, "
            "%u intervals > 1.5 periods\n", seq, wake_n, iv_min / 1000.0, iv_max / 1000.0, late);
    free(x);
    return 0;
}
