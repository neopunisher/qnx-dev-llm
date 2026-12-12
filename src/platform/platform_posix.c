/*
 * platform_posix.c - Linux backend for platform.h.
 *
 * This is the stand-in used to develop and prove the measurement method
 * before the QNX SDP is installed. Linux numbers are NOT QNX numbers.
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include "platform.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

uint64_t plat_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

const char *plat_name(void) { return "linux"; }

int plat_num_cpus(void)
{
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
}

int plat_rt_process_init(uint64_t tick_ns)
{
    (void)tick_ns; /* Linux uses hrtimers; there is no tick to shorten. */
    /* MCL_FUTURE under a small RLIMIT_MEMLOCK makes later mmaps (thread
     * stacks, malloc arenas) fail, so only lock future pages when unlimited. */
    struct rlimit rl;
    int flags = MCL_CURRENT;
    if (getrlimit(RLIMIT_MEMLOCK, &rl) == 0 && rl.rlim_cur == RLIM_INFINITY)
        flags |= MCL_FUTURE;
    else
        fprintf(stderr, "[platform] RLIMIT_MEMLOCK is limited: locking current pages only\n");
    if (mlockall(flags) != 0) {
        fprintf(stderr, "[platform] mlockall failed: %s (continuing)\n", strerror(errno));
        return -1;
    }
    return 0;
}

int plat_make_thread_rt(int prio, int cpu, char *mode, size_t mode_len)
{
    int rt = 0;
    char sched_desc[96];
    char cpu_desc[32] = "any cpu";

    /* SCHED_OTHER threads get 50 us of timer slack by default, which would show
     * up as fake wake latency. Ask for the minimum (needs no privilege). */
    prctl(PR_SET_TIMERSLACK, 1UL, 0, 0, 0);

    if (prio > 0) {
        struct sched_param sp = { .sched_priority = prio };
        int err = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
        if (err == 0) {
            rt = 1;
            snprintf(sched_desc, sizeof sched_desc, "SCHED_FIFO/%d", prio);
        } else {
            snprintf(sched_desc, sizeof sched_desc, "SCHED_OTHER (FIFO denied: %s)", strerror(err));
        }
    } else {
        snprintf(sched_desc, sizeof sched_desc, "SCHED_OTHER (requested)");
    }

    if (cpu >= 0) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(cpu, &set);
        int err = pthread_setaffinity_np(pthread_self(), sizeof set, &set);
        if (err == 0)
            snprintf(cpu_desc, sizeof cpu_desc, "cpu%d", cpu);
        else
            snprintf(cpu_desc, sizeof cpu_desc, "pin cpu%d failed", cpu);
    }
    if (mode && mode_len)
        snprintf(mode, mode_len, "%s %s", sched_desc, cpu_desc);
    return rt;
}

int plat_restrict_cpus_inherit(uint64_t mask)
{
    /* On Linux, affinity set on a thread is inherited by threads it creates. */
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < 64 && i < CPU_SETSIZE; i++)
        if (mask & (1ull << i))
            CPU_SET(i, &set);
    if (sched_setaffinity(0, sizeof set, &set) != 0) {
        fprintf(stderr, "[platform] sched_setaffinity: %s\n", strerror(errno));
        return -1;
    }
    return 0;
}

struct plat_timer {
    uint64_t period_ns;
    uint64_t next_ns;
};

plat_timer *plat_timer_start(uint64_t period_ns)
{
    plat_timer *t = calloc(1, sizeof *t);
    if (!t)
        return NULL;
    t->period_ns = period_ns;
    t->next_ns = plat_now_ns() + period_ns;
    return t;
}

int plat_timer_wait(plat_timer *t, uint64_t *release_ns)
{
    int skipped = 0;
    uint64_t now = plat_now_ns();
    /* If we overran past whole periods, those releases are lost (counted). */
    while (t->next_ns + t->period_ns <= now) {
        t->next_ns += t->period_ns;
        skipped++;
    }
    struct timespec ts = {
        .tv_sec = (time_t)(t->next_ns / 1000000000ull),
        .tv_nsec = (long)(t->next_ns % 1000000000ull),
    };
    int err;
    do {
        err = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
    } while (err == EINTR);
    if (err != 0)
        return -1;
    *release_ns = t->next_ns;
    t->next_ns += t->period_ns;
    return skipped;
}

void plat_timer_stop(plat_timer *t) { free(t); }
