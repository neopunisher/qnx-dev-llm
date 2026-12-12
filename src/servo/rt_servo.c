/*
 * rt_servo - hard real-time robot-arm joint servo loop with deadline accounting.
 *
 * Runs a 2-link arm position servo at a fixed period (default 1 kHz) on a
 * dedicated core at SCHED_FIFO priority, and measures every cycle against its
 * ideal release time. Per-cycle samples are kept in a preallocated buffer and
 * written to CSV only after the run, so the loop does no I/O.
 *
 * A low-priority monitor thread prints one status line per second.
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <errno.h>
#include <getopt.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../platform/platform.h"
#include "arm.h"
#include "rtstats.h"

typedef struct {
    uint64_t release_ns;
    uint32_t wake_ns;
    uint32_t resp_ns;
    uint32_t track_err_um;
    uint16_t skipped;
    uint16_t miss;
} sample_t;

static struct {
    uint64_t period_ns, deadline_ns, tick_ns;
    double duration_s;
    int prio, cpu;
    uint32_t spin_ns;
    const char *log_path, *hist_path, *label;
    int quiet;
} cfg = {
    .period_ns = 1000000, .deadline_ns = 500000, .tick_ns = 0,
    .duration_s = 30, .prio = 80, .cpu = 0, .spin_ns = 0,
    .log_path = NULL, .hist_path = NULL, .label = "rt_servo", .quiet = 0,
};

static atomic_int stop_flag;
static atomic_uint_fast64_t live_cycles, live_misses, live_max_wake, live_max_resp, live_err_um;

static void on_signal(int sig) { (void)sig; atomic_store(&stop_flag, 1); }

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [options]\n"
            "  --period-us N     control period (default 1000)\n"
            "  --deadline-us N   relative deadline from release (default 500)\n"
            "  --duration-s N    run time in seconds (default 30)\n"
            "  --prio N          SCHED_FIFO priority, 0 = don't ask (default 80)\n"
            "  --cpu N           pin to CPU N, -1 = don't pin (default 0)\n"
            "  --tick-us N       QNX only: set ClockPeriod (default: leave alone)\n"
            "  --spin-us N       extra busy work per cycle to model a heavier controller\n"
            "  --log FILE        per-cycle CSV\n"
            "  --hist FILE       latency histogram CSV\n"
            "  --label TEXT      label for the summary\n"
            "  --quiet           no per-second status lines\n",
            argv0);
}

static void parse(int argc, char **argv)
{
    static const struct option opts[] = {
        { "period-us", required_argument, 0, 'p' }, { "deadline-us", required_argument, 0, 'd' },
        { "duration-s", required_argument, 0, 't' }, { "prio", required_argument, 0, 'P' },
        { "cpu", required_argument, 0, 'c' },       { "tick-us", required_argument, 0, 'k' },
        { "spin-us", required_argument, 0, 's' },   { "log", required_argument, 0, 'l' },
        { "hist", required_argument, 0, 'H' },      { "label", required_argument, 0, 'L' },
        { "quiet", no_argument, 0, 'q' },           { "help", no_argument, 0, 'h' },
        { 0, 0, 0, 0 },
    };
    int o;
    while ((o = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        switch (o) {
        case 'p': cfg.period_ns = strtoull(optarg, 0, 10) * 1000u; break;
        case 'd': cfg.deadline_ns = strtoull(optarg, 0, 10) * 1000u; break;
        case 't': cfg.duration_s = atof(optarg); break;
        case 'P': cfg.prio = atoi(optarg); break;
        case 'c': cfg.cpu = atoi(optarg); break;
        case 'k': cfg.tick_ns = strtoull(optarg, 0, 10) * 1000u; break;
        case 's': cfg.spin_ns = (uint32_t)strtoul(optarg, 0, 10) * 1000u; break;
        case 'l': cfg.log_path = optarg; break;
        case 'H': cfg.hist_path = optarg; break;
        case 'L': cfg.label = optarg; break;
        case 'q': cfg.quiet = 1; break;
        default: usage(argv[0]); exit(o == 'h' ? 0 : 2);
        }
    }
    if (cfg.period_ns == 0 || cfg.deadline_ns == 0 || cfg.duration_s <= 0) {
        usage(argv[0]);
        exit(2);
    }
}

static void atomic_max(atomic_uint_fast64_t *a, uint64_t v)
{
    uint64_t cur = atomic_load_explicit(a, memory_order_relaxed);
    while (v > cur && !atomic_compare_exchange_weak(a, &cur, v)) {
    }
}

static void *monitor(void *arg)
{
    (void)arg;
    uint64_t t0 = plat_now_ns();
    while (!atomic_load(&stop_flag)) {
        struct timespec ts = { 1, 0 };
        nanosleep(&ts, NULL);
        if (cfg.quiet)
            continue;
        /* Max values are per interval: exchange with 0. */
        uint64_t mw = atomic_exchange(&live_max_wake, 0);
        uint64_t mr = atomic_exchange(&live_max_resp, 0);
        fprintf(stderr,
                "[%s] t=%5.1fs cycles=%-7llu misses=%-4llu max_wake=%7.1fus max_resp=%7.1fus track_err=%.2fmm\n",
                cfg.label, (plat_now_ns() - t0) / 1e9,
                (unsigned long long)atomic_load(&live_cycles),
                (unsigned long long)atomic_load(&live_misses), mw / 1e3, mr / 1e3,
                atomic_load(&live_err_um) / 1000.0);
    }
    return NULL;
}

static void spin_until(uint64_t t)
{
    while (plat_now_ns() < t) {
    }
}

int main(int argc, char **argv)
{
    parse(argc, argv);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    uint64_t n_max = (uint64_t)(cfg.duration_s * 1e9 / (double)cfg.period_ns) + 1;
    sample_t *samples = calloc(n_max, sizeof *samples);
    rt_stats_t *st = calloc(1, sizeof *st);
    if (!samples || !st) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    rt_stats_init(st, cfg.deadline_ns);
    arm_t arm;
    arm_init(&arm);

    /* Monitor thread first (normal priority, small stack), then touch and lock
     * memory so no page faults happen in the loop. */
    pthread_t mon;
    pthread_attr_t ma;
    pthread_attr_init(&ma);
    pthread_attr_setstacksize(&ma, 256 * 1024);
    int have_mon = pthread_create(&mon, &ma, monitor, NULL) == 0;
    pthread_attr_destroy(&ma);
    if (!have_mon)
        fprintf(stderr, "[%s] monitor thread not started\n", cfg.label);
    memset(samples, 0, n_max * sizeof *samples);
    plat_rt_process_init(cfg.tick_ns);

    char mode[160];
    int rt = plat_make_thread_rt(cfg.prio, cfg.cpu, mode, sizeof mode);
    fprintf(stderr, "[%s] platform=%s cpus=%d sched=%s period=%lluus deadline=%lluus duration=%.0fs\n",
            cfg.label, plat_name(), plat_num_cpus(), mode,
            (unsigned long long)(cfg.period_ns / 1000), (unsigned long long)(cfg.deadline_ns / 1000),
            cfg.duration_s);
    if (!rt)
        fprintf(stderr, "[%s] WARNING: not running with real-time scheduling; results show best-effort behaviour\n",
                cfg.label);

    plat_timer *tm = plat_timer_start(cfg.period_ns);
    if (!tm) {
        fprintf(stderr, "timer start failed\n");
        return 1;
    }

    const double dt = cfg.period_ns / 1e9;
    uint64_t n = 0;
    uint64_t end_ns = plat_now_ns() + (uint64_t)(cfg.duration_s * 1e9);
    while (n < n_max && !atomic_load_explicit(&stop_flag, memory_order_relaxed)) {
        uint64_t release;
        int skipped = plat_timer_wait(tm, &release);
        if (skipped < 0)
            break;
        uint64_t wake = plat_now_ns();

        double late_s = (wake - release) / 1e9 + skipped * dt;
        double err = arm_step(&arm, dt, late_s);
        if (cfg.spin_ns)
            spin_until(wake + cfg.spin_ns);

        uint64_t done = plat_now_ns();
        uint64_t wake_lat = wake - release;
        uint64_t resp = done - release;
        int miss = rt_stats_add(st, wake_lat, resp, skipped);

        sample_t *s = &samples[n++];
        s->release_ns = release;
        s->wake_ns = wake_lat > UINT32_MAX ? UINT32_MAX : (uint32_t)wake_lat;
        s->resp_ns = resp > UINT32_MAX ? UINT32_MAX : (uint32_t)resp;
        s->track_err_um = (uint32_t)(err * 1e6);
        s->skipped = (uint16_t)skipped;
        s->miss = (uint16_t)miss;

        atomic_store_explicit(&live_cycles, n, memory_order_relaxed);
        if (miss)
            atomic_fetch_add_explicit(&live_misses, 1, memory_order_relaxed);
        atomic_max(&live_max_wake, wake_lat);
        atomic_max(&live_max_resp, resp);
        atomic_store_explicit(&live_err_um, s->track_err_um, memory_order_relaxed);
        if (done >= end_ns)
            break;
    }
    plat_timer_stop(tm);
    atomic_store(&stop_flag, 1);
    if (have_mon)
        pthread_join(mon, NULL);

    char label[200];
    snprintf(label, sizeof label, "%s %s %s", cfg.label, plat_name(), mode);
    rt_stats_print(st, stdout, label);
    printf("  arm max tracking error %.3f mm\n", arm.max_track_err * 1e3);

    if (cfg.log_path) {
        FILE *f = fopen(cfg.log_path, "w");
        if (f) {
            fprintf(f, "# rt_servo platform=%s sched=%s period_ns=%llu deadline_ns=%llu\n", plat_name(),
                    mode, (unsigned long long)cfg.period_ns, (unsigned long long)cfg.deadline_ns);
            fprintf(f, "cycle,release_ns,wake_ns,resp_ns,skipped,miss,track_err_um\n");
            for (uint64_t i = 0; i < n; i++)
                fprintf(f, "%llu,%llu,%u,%u,%u,%u,%u\n", (unsigned long long)i,
                        (unsigned long long)samples[i].release_ns, samples[i].wake_ns, samples[i].resp_ns,
                        samples[i].skipped, samples[i].miss, samples[i].track_err_um);
            fclose(f);
        } else {
            fprintf(stderr, "cannot write %s: %s\n", cfg.log_path, strerror(errno));
        }
    }
    if (cfg.hist_path) {
        FILE *f = fopen(cfg.hist_path, "w");
        if (f) {
            rt_stats_write_hist(st, f);
            fclose(f);
        }
    }
    free(samples);
    int misses = (int)st->misses;
    free(st);
    return misses == 0 ? 0 : 3;
}
