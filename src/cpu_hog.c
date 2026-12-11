/*
 * cpu_hog: N busy threads at a chosen priority, to load the system the way a
 * runaway non-critical task would.
 *
 * Usage: cpu_hog [-n threads] [-p prio] [-s seconds]
 *
 * Copyright 2026 Selman Altinay
 * SPDX-License-Identifier: Apache-2.0
 */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static volatile unsigned long sink;

static void *spin(void *arg)
{
    (void)arg;
    for (;;)
        sink++;
    return NULL;
}

int main(int argc, char **argv)
{
    int n = 4, prio = 10, secs = 0, opt;
    while ((opt = getopt(argc, argv, "n:p:s:")) != -1) {
        if (opt == 'n') n = atoi(optarg);
        else if (opt == 'p') prio = atoi(optarg);
        else if (opt == 's') secs = atoi(optarg);
    }
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&a, SCHED_RR);
    struct sched_param sp = { .sched_priority = prio };
    pthread_attr_setschedparam(&a, &sp);
    for (int i = 0; i < n; i++) {
        pthread_t t;
        if (pthread_create(&t, &a, spin, NULL) != 0) {
            perror("cpu_hog");
            return 1;
        }
    }
    fprintf(stderr, "cpu_hog: %d busy threads at priority %d (SCHED_RR)\n", n, prio);
    if (secs > 0) {
        sleep((unsigned)secs);
        return 0;
    }
    for (;;)
        pause();
}
