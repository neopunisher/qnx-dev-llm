/* SPDX-License-Identifier: MIT */
#include "rtstats.h"

#include <string.h>

static void series_init(rt_series_t *r)
{
    memset(r, 0, sizeof *r);
    r->min_ns = UINT64_MAX;
}

static void series_add(rt_series_t *r, uint64_t v)
{
    r->n++;
    r->sum_ns += v;
    if (v < r->min_ns)
        r->min_ns = v;
    if (v > r->max_ns)
        r->max_ns = v;
    uint64_t bin = v / 1000u;
    if (bin > RT_HIST_BINS)
        bin = RT_HIST_BINS;
    r->hist[bin]++;
}

void rt_stats_init(rt_stats_t *s, uint64_t deadline_ns)
{
    memset(s, 0, sizeof *s);
    s->deadline_ns = deadline_ns;
    series_init(&s->wake);
    series_init(&s->response);
}

int rt_stats_add(rt_stats_t *s, uint64_t wake_ns, uint64_t response_ns, int skipped)
{
    s->cycles++;
    series_add(&s->wake, wake_ns);
    series_add(&s->response, response_ns);
    int miss = response_ns > s->deadline_ns;
    if (skipped > 0) {
        s->skipped += (uint64_t)skipped;
        s->misses += (uint64_t)skipped;
    }
    if (miss)
        s->misses++;
    return miss || skipped > 0;
}

uint64_t rt_series_pct(const rt_series_t *r, double pct)
{
    if (r->n == 0)
        return 0;
    uint64_t want = (uint64_t)((pct / 100.0) * (double)r->n + 0.999999);
    if (want == 0)
        want = 1;
    uint64_t acc = 0;
    for (int b = 0; b <= RT_HIST_BINS; b++) {
        acc += r->hist[b];
        if (acc >= want)
            return b == RT_HIST_BINS ? r->max_ns : (uint64_t)(b + 1) * 1000u;
    }
    return r->max_ns;
}

static void series_print(const rt_series_t *r, FILE *f, const char *name)
{
    if (r->n == 0) {
        fprintf(f, "  %-9s (no samples)\n", name);
        return;
    }
    fprintf(f,
            "  %-9s min %7.1f  mean %7.1f  p50 <=%5.0f  p99 <=%5.0f  p99.9 <=%5.0f  max %8.1f us\n",
            name, r->min_ns / 1e3, (double)r->sum_ns / (double)r->n / 1e3,
            rt_series_pct(r, 50) / 1e3, rt_series_pct(r, 99) / 1e3,
            rt_series_pct(r, 99.9) / 1e3, r->max_ns / 1e3);
}

void rt_stats_print(const rt_stats_t *s, FILE *f, const char *label)
{
    fprintf(f, "[%s] cycles %llu  deadline %.0f us  misses %llu (skipped releases %llu)\n",
            label, (unsigned long long)s->cycles, s->deadline_ns / 1e3,
            (unsigned long long)s->misses, (unsigned long long)s->skipped);
    series_print(&s->wake, f, "wake");
    series_print(&s->response, f, "response");
}

void rt_stats_write_hist(const rt_stats_t *s, FILE *f)
{
    fprintf(f, "bin_us,wake_count,response_count\n");
    for (int b = 0; b <= RT_HIST_BINS; b++) {
        if (s->wake.hist[b] || s->response.hist[b])
            fprintf(f, "%d,%u,%u\n", b, s->wake.hist[b], s->response.hist[b]);
    }
}
