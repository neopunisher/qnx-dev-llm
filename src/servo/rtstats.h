/*
 * rtstats.h - fixed-memory latency statistics for a periodic real-time task.
 *
 * Two quantities per cycle, both measured from the ideal release time:
 *   wake latency  = (time the task started running) - release
 *   response time = (time the task finished)        - release
 * A deadline miss is response time > deadline. A skipped release (the task
 * overran a whole period) is also counted as a miss.
 *
 * Histogram: 1 us bins from 0 to RT_HIST_BINS-1 us, plus an overflow bin.
 * No allocation after init, so it is safe to update from the RT thread.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef CT_RTSTATS_H
#define CT_RTSTATS_H

#include <stdint.h>
#include <stdio.h>

#define RT_HIST_BINS 2000 /* 0..1999 us, then overflow */

typedef struct {
    uint64_t n;
    uint64_t min_ns, max_ns, sum_ns;
    uint32_t hist[RT_HIST_BINS + 1];
} rt_series_t;

typedef struct {
    uint64_t deadline_ns;
    uint64_t cycles;
    uint64_t misses;       /* response > deadline */
    uint64_t skipped;      /* releases lost to overrun */
    rt_series_t wake;      /* wake latency */
    rt_series_t response;  /* response time */
} rt_stats_t;

void rt_stats_init(rt_stats_t *s, uint64_t deadline_ns);

/* Record one cycle; returns 1 if it missed the deadline. */
int rt_stats_add(rt_stats_t *s, uint64_t wake_ns, uint64_t response_ns, int skipped);

/* Percentile (0..100) from the histogram, in ns (bin upper edge). */
uint64_t rt_series_pct(const rt_series_t *r, double pct);

void rt_stats_print(const rt_stats_t *s, FILE *f, const char *label);

/* Write "bin_us,wake_count,response_count" rows. */
void rt_stats_write_hist(const rt_stats_t *s, FILE *f);

#endif
