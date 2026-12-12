/*
 * vitals_monitor: the real-time heart of qnx-vitals.
 *
 * Threads
 *   rt      receives ECG frames (MsgReceive) and its own 20 ms timer pulse.
 *           Its base priority is LOW (10). With the default channel it runs
 *           each frame at the priority of the sender (QNX priority
 *           inheritance through message passing); with -F the channel is
 *           created with _NTO_CHF_FIXED_PRIORITY and it stays at 10. That one
 *           flag is the A/B experiment in results/.
 *   resmgr  a resource manager at low priority serving
 *             /dev/vitals/status  current state, text
 *             /dev/vitals/strip   the last 3 s of ECG with beat marks
 *             /dev/vitals/channel "pid chid" of the rt channel
 *           It reads a lock-free snapshot, so a slow reader can never block
 *           the real-time path (no mutex shared with rt).
 *
 * Per frame the rt thread runs the QRS detector and the alarm rules on each
 * sample, stores the response time (done - due), replies, and sends alarm
 * changes to the supervisor as pulses. Every 100 ms it sends the supervisor a
 * heartbeat pulse; no frame for 100 ms raises SIGNAL_LOSS.
 *
 * Usage: vitals_monitor [-F] [-w base_prio] [-t tick_prio] [-D deadline_us] [-o out_prefix]
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <unistd.h>

/* our attribute type must be known before the resmgr headers set defaults */
struct vattr;
#define IOFUNC_ATTR_T struct vattr
#include <sys/iofunc.h>
#include <sys/dispatch.h>

#include "alarms.h"
#include "proto.h"
#include "qrs.h"

#define FS 360
#define STRIP_N (3 * FS)
#define MAX_FRAMES 420000 /* 35 min at 5 ms */
#define MAX_BEATS 16384
#define MAX_ALARMS 8192

/* ---------- snapshot shared with the resource manager (seqlock) ---------- */
typedef struct {
    int64_t sample;          /* last processed sample */
    int64_t beats, last_beat;
    double hr;
    int active[AL_COUNT];
    uint32_t frames, misses;
    uint64_t resp_max_ns, resp_sum_ns;
    int fixed;               /* 1 = fixed-priority channel */
    int16_t strip[STRIP_N];  /* ring indexed by sample % STRIP_N */
    uint8_t beatmark[STRIP_N];
} snap_t;

static snap_t snap;
static volatile unsigned snap_seq;

static void snap_begin(void) { __atomic_add_fetch(&snap_seq, 1, __ATOMIC_ACQ_REL); }
static void snap_end(void) { __atomic_add_fetch(&snap_seq, 1, __ATOMIC_ACQ_REL); }
static void snap_read(snap_t *out)
{
    for (;;) {
        unsigned a = __atomic_load_n(&snap_seq, __ATOMIC_ACQUIRE);
        if (a & 1) {
            sched_yield();
            continue;
        }
        memcpy(out, &snap, sizeof(*out));
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&snap_seq, __ATOMIC_ACQUIRE) == a)
            return;
    }
}

/* ---------- logs, kept in memory and written after the run ---------- */
typedef struct { uint32_t resp_us, in_us, work_us; } frame_log_t;
typedef struct { int64_t sample, decided; } beat_log_t;
typedef struct { alarm_event_t ev; uint64_t t_decided, t_due; unsigned seq; } alarm_log_t;

static frame_log_t *flog;
static beat_log_t *blog;
static alarm_log_t *alog;
static uint32_t nframes, nbeats, nalarms;

static int rt_chid = -1, sup_coid = -1;
static int fixed = 0, base_prio = 10, tick_prio = 45;
static uint64_t deadline_ns = 5000000ull;
static const char *out_prefix = "/tmp/vitals";

/* ---------- resource manager ---------- */
enum { F_STATUS, F_STRIP, F_CHANNEL };
struct vattr {
    iofunc_attr_t attr;
    int kind;
    size_t len;
    char buf[8192];
};
static struct vattr fattr[3];

static size_t render(int kind, char *b, size_t cap)
{
    static snap_t s;
    size_t n = 0;
    if (kind == F_CHANNEL)
        return (size_t)snprintf(b, cap, "%d %d\n", getpid(), rt_chid);
    snap_read(&s);
    if (kind == F_STATUS) {
        n += (size_t)snprintf(b + n, cap - n,
                              "time_s %.3f\nhr_bpm %.1f\nbeats %" PRId64 "\nframes %u\n"
                              "deadline_us %" PRIu64 "\nmisses %u\nresp_mean_us %.1f\nresp_max_us %.1f\n"
                              "channel %s\nalarms",
                              s.sample / (double)FS, s.hr, s.beats, s.frames, deadline_ns / 1000, s.misses,
                              s.frames ? s.resp_sum_ns / 1000.0 / s.frames : 0.0, s.resp_max_ns / 1000.0,
                              s.fixed ? "fixed-priority" : "priority-inheritance");
        int any = 0;
        for (int i = 1; i < AL_COUNT; i++)
            if (s.active[i]) {
                n += (size_t)snprintf(b + n, cap - n, " %s", alarm_name(i));
                any = 1;
            }
        n += (size_t)snprintf(b + n, cap - n, "%s\n", any ? "" : " none");
        return n;
    }
    /* strip: one line per sample (oldest first), "value beatflag", decimated x3 */
    n += (size_t)snprintf(b + n, cap - n, "%" PRId64 " %d\n", s.sample, FS / 3);
    int64_t from = s.sample - STRIP_N + 1;
    if (from < 0)
        from = 0;
    from -= from % 3;
    for (int64_t i = from; i <= s.sample && n + 16 < cap; i += 3) {
        int idx = (int)(i % STRIP_N), mark = 0;
        for (int k = 0; k < 3; k++)
            mark |= s.beatmark[(idx + k) % STRIP_N] && i + k <= s.sample;
        n += (size_t)snprintf(b + n, cap - n, "%d %d\n", s.strip[idx], mark);
    }
    return n;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;
    struct vattr *a = ocb->attr;
    if (ocb->offset == 0)
        a->len = render(a->kind, a->buf, sizeof(a->buf));
    size_t left = (size_t)ocb->offset < a->len ? a->len - (size_t)ocb->offset : 0;
    size_t nb = left < msg->i.nbytes ? left : msg->i.nbytes;
    MsgReply(ctp->rcvid, (long)nb, a->buf + ocb->offset, nb);
    ocb->offset += nb;
    return _RESMGR_NOREPLY;
}

static void *resmgr_thread(void *arg)
{
    (void)arg;
    static resmgr_connect_funcs_t cf;
    static resmgr_io_funcs_t iof;
    resmgr_attr_t ra;
    struct sched_param sp = { .sched_priority = 10 };
    pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
    dispatch_t *dpp = dispatch_create();
    memset(&ra, 0, sizeof(ra));
    ra.nparts_max = 1;
    ra.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.read = io_read;
    const char *paths[3] = { "/dev/vitals/status", "/dev/vitals/strip", CHANNEL_PATH };
    for (int i = 0; i < 3; i++) {
        iofunc_attr_init(&fattr[i].attr, S_IFREG | 0444, NULL, NULL);
        fattr[i].kind = i;
        if (resmgr_attach(dpp, &ra, paths[i], _FTYPE_ANY, 0, &cf, &iof, &fattr[i]) == -1) {
            perror("vitals_monitor: resmgr_attach (run as root)");
            exit(1);
        }
    }
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL)
            continue;
        dispatch_handler(ctp);
    }
    return NULL;
}

/* ---------- the real-time path ---------- */
static qrs_t q;
static alarm_engine_t ae;
static double mwi[256];
static unsigned alarm_seq;

static void emit(alarm_event_t *ev, int n, uint64_t t_due)
{
    uint64_t t = now_ns();
    for (int i = 0; i < n; i++) {
        unsigned seq = alarm_seq++;
        if (nalarms < MAX_ALARMS)
            alog[nalarms++] = (alarm_log_t){ ev[i], t, t_due, seq };
        if (sup_coid != -1)
            MsgSendPulse(sup_coid, 50, CODE_ALARM, alarm_pulse(ev[i].id, ev[i].on, seq));
        snap.active[ev[i].id] = ev[i].on;
    }
}

static void tech_alarm(int id, int on, int64_t sample)
{
    if (ae.active[id] == on)
        return;
    ae.active[id] = on;
    alarm_event_t ev = { id, on, sample, sample };
    snap_begin();
    emit(&ev, 1, now_ns());
    snap_end();
}

static void process_frame(const frame_msg_t *f, uint64_t t_in)
{
    alarm_event_t ev[8];
    /* the detector counts samples from the first one it sees; a replay that starts
       mid-record (ecg_replay -s) needs that count moved to record sample numbers */
    static int64_t base = -1;
    if (base < 0)
        base = f->first;
    snap_begin();
    for (int i = 0; i < f->nsamp; i++) {
        int64_t idx = f->first + i, b;
        int n = 0;
        if (qrs_step(&q, f->s[i], &b)) {
            b += base;
            if (nbeats < MAX_BEATS)
                blog[nbeats++] = (beat_log_t){ b, idx };
            snap.beatmark[b % STRIP_N] = 1;
            snap.beats = q.beats;
            snap.last_beat = b;
            n = alarm_beat(&ae, b, idx, ev);
        }
        n += alarm_tick(&ae, idx, ev + n);
        if (n)
            emit(ev, n, f->release_ns);
        snap.strip[idx % STRIP_N] = f->s[i];
        snap.beatmark[(idx + 1) % STRIP_N] = 0; /* clear the slot about to be reused */
        snap.sample = idx;
    }
    snap.hr = ae.hr;
    uint64_t done = now_ns();
    uint64_t resp = done - f->release_ns;
    snap.frames++;
    snap.resp_sum_ns += resp;
    if (resp > snap.resp_max_ns)
        snap.resp_max_ns = resp;
    if (resp > deadline_ns)
        snap.misses++;
    snap_end();
    if (nframes < MAX_FRAMES)
        flog[nframes++] = (frame_log_t){ (uint32_t)(resp / 1000), (uint32_t)((t_in - f->release_ns) / 1000),
                                          (uint32_t)((done - t_in) / 1000) };
}

static void dump(const end_msg_t *e)
{
    char path[512];
    FILE *fp;
    snprintf(path, sizeof(path), "%s.frames.csv", out_prefix);
    if ((fp = fopen(path, "w"))) {
        fprintf(fp, "resp_us,in_us,work_us\n");
        for (uint32_t i = 0; i < nframes; i++)
            fprintf(fp, "%u,%u,%u\n", flog[i].resp_us, flog[i].in_us, flog[i].work_us);
        fclose(fp);
    }
    snprintf(path, sizeof(path), "%s.beats.csv", out_prefix);
    if ((fp = fopen(path, "w"))) {
        fprintf(fp, "sample,decided\n");
        for (uint32_t i = 0; i < nbeats; i++)
            fprintf(fp, "%" PRId64 ",%" PRId64 "\n", blog[i].sample, blog[i].decided);
        fclose(fp);
    }
    snprintf(path, sizeof(path), "%s.alarms.csv", out_prefix);
    if ((fp = fopen(path, "w"))) {
        fprintf(fp, "alarm,on,onset,decided,t_decided_ns,t_due_ns,seq\n");
        for (uint32_t i = 0; i < nalarms; i++)
            fprintf(fp, "%s,%d,%" PRId64 ",%" PRId64 ",%" PRIu64 ",%" PRIu64 ",%u\n", alarm_name(alog[i].ev.id),
                    alog[i].ev.on, alog[i].ev.onset, alog[i].ev.decided, alog[i].t_decided, alog[i].t_due,
                    alog[i].seq);
        fclose(fp);
    }
    printf("vitals_monitor: channel %s, base prio %d | frames %u (replay sent %u, missed timer ticks %u)\n"
           "  beats %" PRId64 ", alarm transitions %u\n"
           "  response time mean %.1f us, max %.1f us, deadline %" PRIu64 " us, MISSED %u (%.3f%%)\n",
           fixed ? "FIXED priority" : "priority inheritance", base_prio, nframes, e ? e->frames : 0,
           e ? e->late_wakes : 0, q.beats, nalarms, nframes ? snap.resp_sum_ns / 1000.0 / nframes : 0.0,
           snap.resp_max_ns / 1000.0, deadline_ns / 1000, snap.misses,
           nframes ? 100.0 * snap.misses / nframes : 0.0);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    int opt;
    while ((opt = getopt(argc, argv, "Fw:t:D:o:")) != -1) {
        switch (opt) {
        case 'F': fixed = 1; break;
        case 'w': base_prio = atoi(optarg); break;
        case 't': tick_prio = atoi(optarg); break;
        case 'D': deadline_ns = strtoull(optarg, NULL, 10) * 1000ull; break;
        case 'o': out_prefix = optarg; break;
        default:
            fprintf(stderr, "usage: %s [-F] [-w base_prio] [-t tick_prio] [-D deadline_us] [-o prefix]\n",
                    argv[0]);
            return 2;
        }
    }
    flog = calloc(MAX_FRAMES, sizeof(*flog));
    blog = calloc(MAX_BEATS, sizeof(*blog));
    alog = calloc(MAX_ALARMS, sizeof(*alog));
    if (!flog || !blog || !alog)
        return 1;
    qrs_init(&q, FS, mwi, 256);
    alarm_init(&ae, FS);
    snap.fixed = fixed;

    /* the rt channel; -F turns off priority inheritance for this channel only */
    rt_chid = ChannelCreate(fixed ? _NTO_CHF_FIXED_PRIORITY : 0);
    if (rt_chid == -1) {
        perror("vitals_monitor: ChannelCreate");
        return 1;
    }
    struct sched_param sp = { .sched_priority = base_prio };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    sup_coid = name_open(SUPERVISOR_NAME, 0);
    if (sup_coid == -1)
        fprintf(stderr, "vitals_monitor: no supervisor (%s), alarms only logged\n", strerror(errno));

    pthread_t rm;
    pthread_create(&rm, NULL, resmgr_thread, NULL);

    /* 20 ms housekeeping pulse: signal-loss check + heartbeat */
    int self = ConnectAttach(0, 0, rt_chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent sev;
    SIGEV_PULSE_INIT(&sev, self, tick_prio, CODE_TICK, 0);
    timer_t tid;
    timer_create(CLOCK_MONOTONIC, &sev, &tid);
    struct itimerspec its = { { 0, 20000000 }, { 0, 20000000 } };
    timer_settime(tid, 0, &its, NULL);

    printf("vitals_monitor: ready, pid %d chid %d, %s, base priority %d, deadline %" PRIu64 " us\n", getpid(),
           rt_chid, fixed ? "FIXED-priority channel" : "priority-inheritance channel", base_prio,
           deadline_ns / 1000);
    fflush(stdout);

    union { frame_msg_t f; struct _pulse p; struct { uint16_t type; uint16_t pad; end_msg_t e; } end; } m;
    uint64_t last_frame = 0;
    unsigned ticks = 0;
    int started = 0;
    for (;;) {
        int rcvid = MsgReceive(rt_chid, &m, sizeof(m), NULL);
        uint64_t t_in = now_ns();
        if (rcvid == -1)
            continue;
        if (rcvid == 0) {
            if (m.p.code == CODE_TICK) {
                if (started && t_in - last_frame > 100000000ull)
                    tech_alarm(AL_SIGNAL_LOSS, 1, snap.sample);
                if (++ticks % 5 == 0 && sup_coid != -1)
                    MsgSendPulse(sup_coid, tick_prio, CODE_HEARTBEAT, (long)snap.frames);
            }
            continue;
        }
        if (m.f.type == MSG_FRAME) {
            started = 1;
            last_frame = t_in;
            if (ae.active[AL_SIGNAL_LOSS])
                tech_alarm(AL_SIGNAL_LOSS, 0, m.f.first);
            process_frame(&m.f, t_in);
            MsgReply(rcvid, EOK, NULL, 0);
        } else if (m.f.type == MSG_END) {
            end_msg_t e = m.end.e;
            MsgReply(rcvid, EOK, NULL, 0);
            timer_delete(tid);
            if (sup_coid != -1)
                MsgSendPulse(sup_coid, tick_prio, CODE_BYE, 0);
            dump(&e);
            return 0;
        } else {
            MsgError(rcvid, ENOSYS);
        }
    }
}
