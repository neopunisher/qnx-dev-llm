/*
 * platform_qnx.c - QNX Neutrino 8.0 backend for platform.h.
 *
 * STATUS: built with SDP 8.0 (qcc gcc_ntox86_64 12.2.0) and run on a QNX 8.0
 * x86_64 guest under QEMU/KVM on the dev host, Dec 12 2026.
 *
 * QNX-specific mechanisms used:
 *   - ClockPeriod()              : optionally shorten the system tick
 *   - ChannelCreate/ConnectAttach + SIGEV_PULSE_INIT + timer_create/timer_settime
 *                                : each release is a kernel pulse from a one-shot
 *                                  absolute timer, received with MsgReceivePulse()
 *                                  at the thread's priority
 *   - ThreadCtl(_NTO_TCTL_RUNMASK) : pin the control thread to one CPU
 *   - pthread_cluster_set_and_inherit() + startup -c clusters
 *                                : fence llama.cpp's threads off the control CPU
 *   - SCHED_FIFO priorities 1..255 (above 63 needs PROCMGR_AID_PRIORITY; root has it)
 *
 * SPDX-License-Identifier: MIT
 */
#include "platform.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>

#define PULSE_CODE_RELEASE (_PULSE_CODE_MINAVAIL + 1)

/* Releases are placed this far ahead of the system tick they will be served
 * on (see plat_timer_start). Must exceed tick jitter, and it is a floor on the
 * measured wake latency. */
#define TICK_LEAD_NS 50000ull

uint64_t plat_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

const char *plat_name(void) { return "qnx"; }

int plat_num_cpus(void) { return (int)_syspage_ptr->num_cpu; }

int plat_rt_process_init(uint64_t tick_ns)
{
    int rc = 0;
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
        fprintf(stderr, "[platform] mlockall failed: %s\n", strerror(errno));
        rc = -1;
    }
    if (tick_ns > 0) {
        struct _clockperiod newp = { .nsec = (uint32_t)tick_ns, .fract = 0 };
        struct _clockperiod oldp;
        if (ClockPeriod(CLOCK_REALTIME, &newp, &oldp, 0) == -1) {
            fprintf(stderr, "[platform] ClockPeriod(%llu ns) failed: %s\n",
                    (unsigned long long)tick_ns, strerror(errno));
            rc = -1;
        } else {
            fprintf(stderr, "[platform] tick %u ns -> %u ns\n", oldp.nsec, newp.nsec);
        }
    }
    return rc;
}

int plat_make_thread_rt(int prio, int cpu, char *mode, size_t mode_len)
{
    int rt = 0;
    char sched_desc[96];
    char cpu_desc[32] = "any cpu";

    if (prio > 0) {
        struct sched_param sp;
        memset(&sp, 0, sizeof sp);
        sp.sched_priority = prio;
        int err = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
        if (err == EOK) {
            rt = 1;
            snprintf(sched_desc, sizeof sched_desc, "SCHED_FIFO/%d", prio);
        } else {
            snprintf(sched_desc, sizeof sched_desc, "SCHED_RR default (FIFO/%d denied: %s)",
                     prio, strerror(err));
        }
    } else {
        snprintf(sched_desc, sizeof sched_desc, "default policy (requested)");
    }

    if (cpu >= 0) {
        if (ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)(1u << cpu)) != -1)
            snprintf(cpu_desc, sizeof cpu_desc, "cpu%d", cpu);
        else
            snprintf(cpu_desc, sizeof cpu_desc, "runmask cpu%d failed", cpu);
    }
    if (mode && mode_len)
        snprintf(mode, mode_len, "%s %s", sched_desc, cpu_desc);
    return rt;
}

/* Find a scheduling cluster whose CPU set is exactly `mask` (system page). */
static const char *find_cluster(uint64_t mask)
{
    unsigned esz = SYSPAGE_ELEMENT_SIZE(cluster);
    unsigned n = esz ? SYSPAGE_ENTRY_SIZE(cluster) / esz : 0;
    const char *strings = SYSPAGE_ENTRY(strings)->data;
    for (unsigned i = 0; i < n; i++) {
        const struct cluster_entry *c = SYSPAGE_ARRAY_IDX(cluster, i);
        if (c->cpumask == mask)
            return strings + c->name;
    }
    return NULL;
}

int plat_restrict_cpus_inherit(uint64_t mask)
{
    /* QNX 8.0 groups CPUs into scheduling clusters, and a runmask must equal
     * one of them: by default _all and one _cpu-N per CPU. So "every CPU but
     * cpu0" (0xe on 4 CPUs) is refused with EINVAL unless the image defines
     * that set as a cluster with the startup option -c (our images use
     * `-c llm:<mask>`, see qnx/snippets). Join the matching cluster, for this
     * thread and every thread it creates (llama.cpp's workers). */
    const char *name = find_cluster(mask);
    if (name) {
        int err = pthread_cluster_set_and_inherit(0, name, name);
        if (err == EOK) {
            fprintf(stderr, "[platform] joined cluster %s (cpus %#llx), inherited by new threads\n", name,
                    (unsigned long long)mask);
            return 0;
        }
        fprintf(stderr, "[platform] pthread_cluster_set_and_inherit(%s): %s\n", name, strerror(err));
        return -1;
    }
    fprintf(stderr,
            "[platform] no scheduling cluster has cpus %#llx; define one at boot with "
            "startup -c name:%#llx (QNX 8.0 runmasks must match a cluster)\n",
            (unsigned long long)mask, (unsigned long long)mask);
    return -1;
}

struct plat_timer {
    int chid;
    int coid;
    timer_t tid;
    uint64_t period_ns;
    uint64_t next_ns; /* ideal release time of the next job */
    unsigned flags;   /* TIMER_ABSTIME, plus TIMER_PRECISE when allowed */
};

/* Arm the timer as a one-shot at an absolute CLOCK_MONOTONIC time.
 *
 * Why not a periodic (it_interval) timer: a periodic timer's reload is counted
 * in kernel ticks, and on the QEMU/KVM guest those ticks run slightly slow
 * relative to the TSC that CLOCK_MONOTONIC reads (0.2-0.3% measured on the dev host),
 * so the releases fell further behind every cycle (21-32 ms after 10 s). An
 * absolute one-shot re-armed at each ideal release cannot accumulate drift:
 * each pulse is at most one tick late.
 *
 * TIMER_PRECISE (QNX 8.0) asks for a high-resolution expiry instead of the next
 * 1 ms tick; it needs the HIGH_RESOLUTION_TIMER ability (root has it). Without
 * it, wake latency is mostly the phase between our releases and the tick
 * (measured 168 us in one run, 570 us in the next), and ClockPeriod() cannot
 * shorten the tick on 8.0 (it returns ENOTSUP). */
static int arm_at(plat_timer *t, uint64_t when_ns)
{
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    its.it_value.tv_sec = (time_t)(when_ns / 1000000000ull);
    its.it_value.tv_nsec = (long)(when_ns % 1000000000ull);
    return timer_settime(t->tid, (int)t->flags, &its, NULL);
}

plat_timer *plat_timer_start(uint64_t period_ns)
{
    plat_timer *t = calloc(1, sizeof *t);
    if (!t)
        return NULL;
    t->period_ns = period_ns;
    t->chid = ChannelCreate(_NTO_CHF_PRIVATE);
    if (t->chid == -1)
        goto fail;
    t->coid = ConnectAttach(0, 0, t->chid, _NTO_SIDE_CHANNEL, 0);
    if (t->coid == -1)
        goto fail;

    /* Deliver the pulse at the caller's current priority so the receive
     * unblocks us at our real-time priority. */
    struct sched_param sp;
    int policy;
    pthread_getschedparam(pthread_self(), &policy, &sp);

    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, t->coid, sp.sched_priority, PULSE_CODE_RELEASE, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &t->tid) == -1)
        goto fail;

    t->flags = TIMER_ABSTIME | TIMER_PRECISE;
    if (arm_at(t, plat_now_ns() + period_ns) == -1) {
        fprintf(stderr, "[platform] TIMER_PRECISE refused (%s); using tick-based timer\n",
                strerror(errno));
        t->flags = TIMER_ABSTIME;
        if (arm_at(t, plat_now_ns() + period_ns) == -1)
            goto fail;
    }

    /* Phase-align to the system tick. On this guest the expiry is still
     * served on the 1 ms tick even with TIMER_PRECISE, so the wake latency of
     * every cycle would otherwise be the arbitrary phase between our releases
     * and the tick (168 us in one run, 654 us in another). Take one pulse,
     * note when it arrived (= a tick), and put every later release
     * TICK_LEAD_NS before a tick. Releases stay strictly periodic and every
     * cycle is still measured against its ideal release time. */
    struct _pulse pulse;
    while (MsgReceivePulse(t->chid, &pulse, sizeof pulse, NULL) == -1 && errno == EINTR) {
    }
    uint64_t tick = plat_now_ns();
    t->next_ns = tick + 2 * period_ns - TICK_LEAD_NS;
    if (arm_at(t, t->next_ns) == -1)
        goto fail;
    fprintf(stderr, "[platform] release timer: one-shot absolute%s, tick-aligned (lead %llu us)\n",
            (t->flags & TIMER_PRECISE) ? " + TIMER_PRECISE" : "",
            TICK_LEAD_NS / 1000ull);
    return t;
fail:
    fprintf(stderr, "[platform] timer setup failed: %s\n", strerror(errno));
    free(t);
    return NULL;
}

int plat_timer_wait(plat_timer *t, uint64_t *release_ns)
{
    struct _pulse pulse;
    for (;;) {
        if (MsgReceivePulse(t->chid, &pulse, sizeof pulse, NULL) == -1) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (pulse.code == PULSE_CODE_RELEASE)
            break;
    }
    /* Same accounting as the POSIX backend: if we woke after whole further
     * periods had passed, those releases are lost and counted as skipped;
     * this job runs for the latest release that is due, and its lateness
     * shows up as wake latency, so overruns are never hidden. */
    int skipped = 0;
    uint64_t now = plat_now_ns();
    while (t->next_ns + t->period_ns <= now) {
        t->next_ns += t->period_ns;
        skipped++;
    }
    *release_ns = t->next_ns;
    t->next_ns += t->period_ns;
    if (arm_at(t, t->next_ns) == -1)
        return -1;
    return skipped;
}

void plat_timer_stop(plat_timer *t)
{
    if (!t)
        return;
    timer_delete(t->tid);
    ConnectDetach(t->coid);
    ChannelDestroy(t->chid);
    free(t);
}
