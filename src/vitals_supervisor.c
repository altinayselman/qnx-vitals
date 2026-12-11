/*
 * vitals_supervisor: alarm annunciator and watchdog, at the highest priority.
 *
 * - Receives alarm pulses from the monitor and annunciates them (here: a
 *   coloured line on the console; on a device this would drive the speaker
 *   and the LED). Each annunciation is time-stamped so the end-to-end latency
 *   from the monitor's decision can be measured.
 * - Expects a heartbeat pulse every 100 ms. If none arrives for 300 ms it
 *   raises the technical alarm MONITOR_FAULT on its own: a stalled or killed
 *   monitor can never fail silently.
 *
 * Usage: vitals_supervisor [-p prio] [-W watchdog_ms] [-o out_prefix] [-q]
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: Apache-2.0
 */
#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <unistd.h>

#include "alarms.h"
#include "proto.h"

#define MAX_LOG 16384
typedef struct { uint64_t t; int id, on; unsigned seq; } ann_t;
static ann_t annlog[MAX_LOG];
static unsigned nann;
static uint64_t t_start;
static int quiet;
static volatile sig_atomic_t stop;
static void on_term(int s) { (void)s; stop = 1; }

static void annunciate(uint64_t t, int id, int on, unsigned seq, const char *src)
{
    if (nann < MAX_LOG)
        annlog[nann++] = (ann_t){ t, id, on, seq };
    if (quiet && id != AL_MONITOR_FAULT && id != AL_SIGNAL_LOSS)
        return;
    const char *col = on ? (id >= AL_SIGNAL_LOSS ? "\033[1;33m" : "\033[1;31m") : "\033[32m";
    printf("%s[%9.3f s] %-7s %-13s (%s)\033[0m\n", col, (t - t_start) / 1e9, on ? "ALARM" : "cleared",
           alarm_name(id), src);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    int prio = 60, opt;
    long wd_ms = 300;
    const char *out = "/tmp/vitals";
    while ((opt = getopt(argc, argv, "p:W:o:q")) != -1) {
        switch (opt) {
        case 'p': prio = atoi(optarg); break;
        case 'W': wd_ms = atol(optarg); break;
        case 'o': out = optarg; break;
        case 'q': quiet = 1; break;
        default:
            fprintf(stderr, "usage: %s [-p prio] [-W watchdog_ms] [-o prefix] [-q]\n", argv[0]);
            return 2;
        }
    }
    struct sched_param sp = { .sched_priority = prio };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    name_attach_t *att = name_attach(NULL, SUPERVISOR_NAME, 0);
    if (!att) {
        perror("vitals_supervisor: name_attach");
        return 1;
    }
    int self = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self, prio, CODE_SUP_TICK, 0);
    timer_t tid;
    timer_create(CLOCK_MONOTONIC, &ev, &tid);
    struct itimerspec its = { { 0, 50000000 }, { 0, 50000000 } };
    timer_settime(tid, 0, &its, NULL);

    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);
    t_start = now_ns();
    printf("vitals_supervisor: priority %d, watchdog %ld ms, waiting for the monitor\n", prio, wd_ms);
    fflush(stdout);

    union { struct _pulse p; struct _io_connect c; char raw[512]; } m;
    uint64_t last_hb = 0;
    int fault = 0, bye = 0;
    for (;;) {
        int rcvid = MsgReceive(att->chid, &m, sizeof(m), NULL);
        uint64_t t = now_ns();
        if (stop)
            goto done;
        if (rcvid == -1)
            continue;
        if (rcvid > 0) { /* name_open() connect, or anything else */
            if (m.c.type == _IO_CONNECT)
                MsgReply(rcvid, EOK, NULL, 0);
            else
                MsgError(rcvid, ENOSYS);
            continue;
        }
        switch (m.p.code) {
        case CODE_HEARTBEAT:
            last_hb = t;
            if (fault) {
                fault = 0;
                annunciate(t, AL_MONITOR_FAULT, 0, 0, "heartbeat back");
            }
            break;
        case CODE_ALARM: {
            long v = m.p.value.sival_long;
            annunciate(t, (int)(v & 0xff), (int)((v >> 8) & 1), (unsigned)((v >> 9) & 0x3fffff), "monitor");
            break;
        }
        case CODE_SUP_TICK:
            if (!bye && last_hb && !fault && t - last_hb > (uint64_t)wd_ms * 1000000ull) {
                fault = 1;
                annunciate(t, AL_MONITOR_FAULT, 1, 0, "no heartbeat");
            }
            break;
        case CODE_BYE:
            bye = 1;
            break;
        case _PULSE_CODE_DISCONNECT:
            ConnectDetach(m.p.scoid);
            if (bye)
                goto done;
            break;
        default:
            break;
        }
    }
done:;
    char path[512];
    snprintf(path, sizeof(path), "%s.annunciated.csv", out);
    FILE *fp = fopen(path, "w");
    if (fp) {
        fprintf(fp, "t_ns,alarm,on,seq\n");
        for (unsigned i = 0; i < nann; i++)
            fprintf(fp, "%" PRIu64 ",%s,%d,%u\n", annlog[i].t, alarm_name(annlog[i].id), annlog[i].on, annlog[i].seq);
        fclose(fp);
    }
    printf("vitals_supervisor: %u annunciations logged\n", nann);
    return 0;
}
