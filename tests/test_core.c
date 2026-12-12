/*
 * Unit tests for the OS-independent parts: /dev/llm session protocol,
 * latency statistics, and the arm servo model. Runs on Linux and QNX.
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/devllm/devllm.h"
#include "../src/servo/arm.h"
#include "../src/servo/rtstats.h"

static int failures;
#define CHECK(c)                                                                \
    do {                                                                        \
        if (!(c)) {                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            failures++;                                                         \
        }                                                                       \
    } while (0)

static size_t read_all(devllm_session *s, char *out, size_t cap)
{
    size_t n = 0;
    ssize_t r;
    while ((r = devllm_session_read(s, out + n, cap - n - 1, 0)) > 0)
        n += (size_t)r;
    out[n] = 0;
    return n;
}

static void test_session_rdwr(devllm *d)
{
    devllm_session *s = devllm_session_open(d);
    devllm_session_write(s, "pick ", 5);
    devllm_session_write(s, "up the cup", 10);
    char out[1024];
    read_all(s, out, sizeof out);
    CHECK(strstr(out, "You said: pick up the cup") != NULL);
    /* a second prompt on the same descriptor starts a new exchange */
    devllm_session_write(s, "again", 5);
    read_all(s, out, sizeof out);
    CHECK(strstr(out, "You said: again") != NULL);
    CHECK(strstr(out, "cup") == NULL);
    devllm_session_close(s);
}

static void test_echo_then_cat(devllm *d)
{
    devllm_session *w = devllm_session_open(d); /* echo "..." > /dev/llm */
    devllm_session_write(w, "status?", 7);
    devllm_session_close(w);
    devllm_session *r = devllm_session_open(d); /* cat /dev/llm */
    char out[1024];
    read_all(r, out, sizeof out);
    CHECK(strstr(out, "You said: status?") != NULL);
    devllm_session_close(r);
}

static void test_nonblock(devllm *d)
{
    devllm_session *s = devllm_session_open(d);
    devllm_session_write(s, "x", 1);
    char buf[64];
    ssize_t r = devllm_session_read(s, buf, sizeof buf, 1);
    CHECK(r == -11 /* -EAGAIN */ || r > 0);
    char out[1024];
    read_all(s, out, sizeof out);
    devllm_session_close(s);
}

typedef struct {
    devllm *d;
    int idx;
    int ok;
} cl_t;

static void *client(void *arg)
{
    cl_t *c = arg;
    char p[32], out[1024];
    snprintf(p, sizeof p, "client-%d", c->idx);
    devllm_session *s = devllm_session_open(c->d);
    devllm_session_write(s, p, strlen(p));
    read_all(s, out, sizeof out);
    c->ok = strstr(out, p) != NULL;
    devllm_session_close(s);
    return NULL;
}

static void test_concurrent(devllm *d)
{
    enum { N = 6 };
    pthread_t t[N];
    cl_t c[N];
    for (int i = 0; i < N; i++) {
        c[i] = (cl_t){ d, i, 0 };
        pthread_create(&t[i], NULL, client, &c[i]);
    }
    for (int i = 0; i < N; i++) {
        pthread_join(t[i], NULL);
        CHECK(c[i].ok);
    }
}

static void test_rtstats(void)
{
    rt_stats_t *s = calloc(1, sizeof *s);
    rt_stats_init(s, 500000);
    for (int i = 0; i < 1000; i++)
        rt_stats_add(s, (uint64_t)(i % 100) * 1000 + 500, (uint64_t)(i % 100) * 1000 + 900, 0);
    CHECK(s->misses == 0);
    CHECK(s->cycles == 1000);
    CHECK(rt_series_pct(&s->wake, 50) == 50000);
    CHECK(rt_series_pct(&s->wake, 100) == 100000);
    CHECK(s->wake.max_ns == 99500);
    rt_stats_add(s, 10000, 600000, 0); /* response over deadline */
    rt_stats_add(s, 10000, 20000, 2);  /* two skipped releases */
    CHECK(s->misses == 3);
    CHECK(s->skipped == 2);
    rt_stats_add(s, 5000000000ull, 5000000000ull, 0); /* overflow bin */
    CHECK(s->wake.hist[RT_HIST_BINS] == 1);
    CHECK(rt_series_pct(&s->wake, 100) == 5000000000ull);
    free(s);
}

static void test_arm(void)
{
    arm_t a;
    arm_init(&a);
    double q1, q2, x, y;
    CHECK(arm_ik(&a, 0.5, 0.2, &q1, &q2) == 0);
    arm_fk(&a, q1, q2, &x, &y);
    CHECK(fabs(x - 0.5) < 1e-9 && fabs(y - 0.2) < 1e-9);
    CHECK(arm_ik(&a, 2.0, 0.0, &q1, &q2) != 0); /* out of reach */

    /* 5 s at 1 kHz on time: tracking error stays small */
    double worst = 0;
    for (int i = 0; i < 5000; i++) {
        double e = arm_step(&a, 0.001, 0.0);
        if (i > 500 && e > worst)
            worst = e;
    }
    CHECK(worst < 0.002); /* < 2 mm */
    printf("arm on-time worst tracking error after settling: %.3f mm\n", worst * 1e3);

    /* same run with 20 ms stalls every 500 cycles: error must be visibly worse */
    arm_t b;
    arm_init(&b);
    double worst_b = 0;
    for (int i = 0; i < 5000; i++) {
        double e = arm_step(&b, 0.001, (i % 500 == 499) ? 0.020 : 0.0);
        if (i > 500 && e > worst_b)
            worst_b = e;
    }
    printf("arm with 20 ms stalls worst tracking error: %.3f mm\n", worst_b * 1e3);
    CHECK(worst_b > worst * 2);
}

int main(void)
{
    devllm *d = devllm_create(llm_fake_backend(1000), 64, NULL);
    test_session_rdwr(d);
    test_echo_then_cat(d);
    test_nonblock(d);
    test_concurrent(d);
    devllm_destroy(d);
    test_rtstats();
    test_arm();
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("all tests passed\n");
    return 0;
}
