/*
 * vitals_view: bedside-style console display. It only reads the monitor's
 * files (/dev/vitals/status, /dev/vitals/strip) and runs at low priority: the
 * display may lag under load, the alarm path never waits for it.
 *
 * Usage: vitals_view [-r refresh_ms] [-n count] [-w columns] [-a annunciator_log]
 *   -a  also show the last lines the supervisor printed (its stdout redirected
 *       to a file, e.g. in /dev/shmem)
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: MIT
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ROWS 11

static int slurp(const char *path, char *buf, size_t cap)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    size_t n = 0;
    ssize_t r;
    while (n + 1 < cap && (r = read(fd, buf + n, cap - 1 - n)) > 0)
        n += (size_t)r;
    close(fd);
    buf[n] = 0;
    return (int)n;
}

static const char *field(const char *s, const char *key)
{
    static char ring[12][160]; /* several fields are used in one printf: one buffer each */
    static unsigned next;
    char *v = ring[next++ % 12];
    size_t k = strlen(key);
    for (const char *p = s; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
        if (!strncmp(p, key, k) && p[k] == ' ') {
            size_t i = 0;
            for (p += k + 1; *p && *p != '\n' && i + 1 < sizeof(ring[0]); p++)
                v[i++] = *p;
            v[i] = 0;
            return v;
        }
    return "?";
}

int main(int argc, char **argv)
{
    int refresh = 200, count = -1, cols = 90, opt, seen = 0;
    const char *annlog = NULL;
    while ((opt = getopt(argc, argv, "r:n:w:a:")) != -1) {
        if (opt == 'a') annlog = optarg;
        if (opt == 'r') refresh = atoi(optarg);
        else if (opt == 'n') count = atoi(optarg);
        else if (opt == 'w') cols = atoi(optarg);
    }
    if (cols > 200)
        cols = 200;
    static char st[4096], sb[65536];
    static int val[2048], mark[2048];
    printf("\033[2J");
    while (count != 0) {
        if (count > 0)
            count--;
        if (slurp("/dev/vitals/status", st, sizeof(st)) < 0 || slurp("/dev/vitals/strip", sb, sizeof(sb)) < 0) {
            if (seen)
                break; /* the monitor has ended */
            printf("\033[H\033[2Kwaiting for vitals_monitor (/dev/vitals)...\n");
            fflush(stdout);
            usleep(500000);
            continue;
        }
        seen = 1;
        /* strip: header line, then "value beatflag" per point */
        int n = 0;
        char *p = strchr(sb, '\n');
        while (p && *++p && n < 2048) {
            if (sscanf(p, "%d %d", &val[n], &mark[n]) == 2)
                n++;
            p = strchr(p, '\n');
        }
        char alarms[160];
        snprintf(alarms, sizeof(alarms), "%s", field(st, "alarms"));
        int alarm = strcmp(alarms, "none") != 0;

        printf("\033[H\033[1mqnx-vitals\033[0m  QNX 8.0  |  t = %s s  |  %s\033[K\n", field(st, "time_s"),
               field(st, "channel"));
        printf("\n   HR \033[1;%dm%6s\033[0m bpm     beats %s     frames %s\033[K\n", alarm ? 31 : 32,
               field(st, "hr_bpm"), field(st, "beats"), field(st, "frames"));
        printf("   deadline %s us   missed %s   response mean %s us  max %s us\033[K\n\n",
               field(st, "deadline_us"), field(st, "misses"), field(st, "resp_mean_us"), field(st, "resp_max_us"));

        /* ECG trace, min/max per column, 3 s across the screen */
        if (n > 1) {
            int per = (n + cols - 1) / cols, lo = val[0], hi = val[0];
            for (int i = 0; i < n; i++) {
                if (val[i] < lo) lo = val[i];
                if (val[i] > hi) hi = val[i];
            }
            if (hi - lo < 100) { hi += 50; lo -= 50; }
            char grid[ROWS][201];
            char beat[201];
            memset(grid, ' ', sizeof(grid));
            memset(beat, ' ', sizeof(beat));
            int ncol = (n + per - 1) / per;
            for (int c = 0; c < ncol; c++) {
                int a = val[c * per], b = a, m = 0;
                for (int i = c * per; i < (c + 1) * per && i < n; i++) {
                    if (val[i] < a) a = val[i];
                    if (val[i] > b) b = val[i];
                    m |= mark[i];
                }
                int ra = (ROWS - 1) - (a - lo) * (ROWS - 1) / (hi - lo);
                int rb = (ROWS - 1) - (b - lo) * (ROWS - 1) / (hi - lo);
                for (int r = rb; r <= ra; r++)
                    grid[r][c] = '#';
                if (m)
                    beat[c] = '^';
            }
            for (int r = 0; r < ROWS; r++) {
                grid[r][ncol] = 0;
                printf("   \033[32m%s\033[0m\033[K\n", grid[r]);
            }
            beat[ncol] = 0;
            printf("   \033[1;36m%s\033[0m\033[K\n", beat);
        }
        if (alarm)
            printf("\n   \033[1;37;41m ALARM: %s \033[0m\033[K\n", alarms);
        else
            printf("\n   \033[1;30;42m no active alarm \033[0m\033[K\n");
        if (annlog) {
            static char al[16384];
            int len = slurp(annlog, al, sizeof(al));
            printf("\n   \033[1msupervisor (priority 60): last annunciations\033[0m\033[K\n");
            if (len > 0) {
                const char *lines[4] = { 0 };
                int nl = 0;
                for (char *q = al; *q; ) {
                    char *e = strchr(q, '\n');
                    if (e) *e = 0;
                    if (strstr(q, "ALARM") || strstr(q, "cleared")) { lines[nl % 4] = q; nl++; }
                    if (!e) break;
                    q = e + 1;
                }
                int k = nl < 4 ? 0 : nl % 4;
                for (int i = 0; i < 4; i++) {
                    const char *l = lines[(k + i) % 4];
                    printf("   %s\033[0m\033[K\n", l ? l : "");
                }
            }
        }
        printf("\033[J");
        fflush(stdout);
        usleep((useconds_t)refresh * 1000);
    }
    return 0;
}
