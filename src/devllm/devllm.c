/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "devllm.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_OUTPUT (256u * 1024u)
#define MAX_PROMPT (64u * 1024u)

struct devllm_job {
    uint64_t id;
    int refs;          /* protected by devllm.mu */
    char *prompt;
    size_t prompt_len;
    char *out;
    size_t out_len, out_cap;
    int done;
    int ntok;
    uint64_t t0;       /* generation start (batched mode) */
    devllm_job *next;  /* queue link */
    devllm *d;
};

struct devllm {
    llm_backend_t be;
    int max_tokens;
    FILE *token_log;
    pthread_mutex_t mu;
    pthread_cond_t work_cv;  /* queue non-empty or stopping */
    pthread_cond_t out_cv;   /* any job produced output or finished */
    devllm_job *q_head, *q_tail;
    devllm_job *latest;
    uint64_t next_id;
    int stopping;
    pthread_t worker;
    devllm_stats_t stats;
    pthread_mutex_t log_mu;
    int parallel;
};

struct devllm_session {
    devllm *d;
    devllm_job *job;
    char *prompt;
    size_t prompt_len, prompt_cap;
    uint64_t off;
};

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void tlog(devllm *d, uint64_t job, const char *ev, int count)
{
    if (!d->token_log)
        return;
    pthread_mutex_lock(&d->log_mu);
    fprintf(d->token_log, "%llu,%llu,%s,%d\n", (unsigned long long)now_ns(), (unsigned long long)job, ev, count);
    pthread_mutex_unlock(&d->log_mu);
}

/* --- job refcounting (caller holds d->mu) --- */
static void job_put_locked(devllm_job *j)
{
    if (--j->refs == 0) {
        free(j->prompt);
        free(j->out);
        free(j);
    }
}

void devllm_job_put(devllm_job *j)
{
    if (!j)
        return;
    devllm *d = j->d;
    pthread_mutex_lock(&d->mu);
    job_put_locked(j);
    pthread_mutex_unlock(&d->mu);
}

uint64_t devllm_job_id(const devllm_job *j) { return j->id; }

/* --- generation --- */
static int emit_cb(void *user, const char *piece, size_t len)
{
    devllm_job *j = user;
    devllm *d = j->d;
    pthread_mutex_lock(&d->mu);
    int stop = 0;
    if (j->out_len + len > MAX_OUTPUT) {
        stop = 1;
    } else {
        if (j->out_len + len > j->out_cap) {
            size_t nc = j->out_cap ? j->out_cap : 4096;
            while (nc < j->out_len + len)
                nc *= 2;
            char *p = realloc(j->out, nc);
            if (!p) {
                stop = 1;
                goto out;
            }
            j->out = p;
            j->out_cap = nc;
        }
        memcpy(j->out + j->out_len, piece, len);
        j->out_len += len;
        j->ntok++;
        d->stats.tokens++;
        pthread_cond_broadcast(&d->out_cv);
    }
out:;
    int n = j->ntok;
    stop |= d->stopping;
    pthread_mutex_unlock(&d->mu);
    tlog(d, j->id, "token", n);
    return stop;
}

/* --- continuous batching: callbacks for llm_backend_t.run_batched --- */
static const char *batch_next(void *ctx, int block, void **user)
{
    devllm *d = ctx;
    pthread_mutex_lock(&d->mu);
    while (block && !d->q_head && !d->stopping)
        pthread_cond_wait(&d->work_cv, &d->mu);
    if (d->stopping || !d->q_head) {
        pthread_mutex_unlock(&d->mu);
        return NULL;
    }
    devllm_job *j = d->q_head;
    d->q_head = j->next;
    if (!d->q_head)
        d->q_tail = NULL;
    j->next = NULL;
    d->stats.queued--;
    d->stats.busy++;
    pthread_mutex_unlock(&d->mu);
    j->t0 = now_ns();
    tlog(d, j->id, "start", 0);
    *user = j;
    return j->prompt;
}

static void batch_done(void *ctx, void *user, int n)
{
    devllm *d = ctx;
    devllm_job *j = user;
    uint64_t dt = now_ns() - j->t0;
    tlog(d, j->id, "end", n);
    fprintf(stderr, "[devllm] job %llu: %d tokens in %.2fs (%.1f tok/s)\n", (unsigned long long)j->id, n,
            dt / 1e9, n > 0 ? n / (dt / 1e9) : 0.0);
    pthread_mutex_lock(&d->mu);
    j->done = 1;
    d->stats.busy--;
    d->stats.jobs_done++;
    d->stats.gen_ns += dt;
    pthread_cond_broadcast(&d->out_cv);
    job_put_locked(j); /* queue's reference */
    pthread_mutex_unlock(&d->mu);
}

static void *worker_main(void *arg)
{
    devllm *d = arg;
    if (d->parallel > 1 && d->be.run_batched) {
        llm_batch_io_t io = { batch_next, batch_done, emit_cb, d };
        d->be.run_batched(d->be.impl, d->parallel, d->max_tokens, &io);
        return NULL;
    }
    pthread_mutex_lock(&d->mu);
    for (;;) {
        while (!d->q_head && !d->stopping)
            pthread_cond_wait(&d->work_cv, &d->mu);
        if (d->stopping)
            break;
        devllm_job *j = d->q_head;
        d->q_head = j->next;
        if (!d->q_head)
            d->q_tail = NULL;
        d->stats.queued--;
        d->stats.busy = 1;
        pthread_mutex_unlock(&d->mu);

        tlog(d, j->id, "start", 0);
        uint64_t t0 = now_ns();
        int n = d->be.generate(d->be.impl, j->prompt, d->max_tokens, emit_cb, j);
        uint64_t dt = now_ns() - t0;
        tlog(d, j->id, "end", n);
        fprintf(stderr, "[devllm] job %llu: %d tokens in %.2fs (%.1f tok/s)\n", (unsigned long long)j->id,
                n, dt / 1e9, n > 0 ? n / (dt / 1e9) : 0.0);

        pthread_mutex_lock(&d->mu);
        j->done = 1;
        d->stats.busy = 0;
        d->stats.jobs_done++;
        d->stats.gen_ns += dt;
        pthread_cond_broadcast(&d->out_cv);
        job_put_locked(j); /* queue's reference */
    }
    pthread_mutex_unlock(&d->mu);
    return NULL;
}

devllm *devllm_create(llm_backend_t backend, int max_tokens, FILE *token_log)
{
    return devllm_create_parallel(backend, max_tokens, 1, token_log);
}

devllm *devllm_create_parallel(llm_backend_t backend, int max_tokens, int parallel, FILE *token_log)
{
    devllm *d = calloc(1, sizeof *d);
    if (!d)
        return NULL;
    d->be = backend;
    d->parallel = parallel > 0 ? parallel : 1;
    d->max_tokens = max_tokens > 0 ? max_tokens : 128;
    d->token_log = token_log;
    d->next_id = 1;
    pthread_mutex_init(&d->mu, NULL);
    pthread_mutex_init(&d->log_mu, NULL);
    pthread_cond_init(&d->work_cv, NULL);
    pthread_cond_init(&d->out_cv, NULL);
    if (token_log)
        fprintf(token_log, "t_ns,job,event,count\n");
    if (pthread_create(&d->worker, NULL, worker_main, d) != 0) {
        free(d);
        return NULL;
    }
    return d;
}

void devllm_destroy(devllm *d)
{
    if (!d)
        return;
    pthread_mutex_lock(&d->mu);
    d->stopping = 1;
    pthread_cond_broadcast(&d->work_cv);
    pthread_cond_broadcast(&d->out_cv);
    pthread_mutex_unlock(&d->mu);
    pthread_join(d->worker, NULL);
    pthread_mutex_lock(&d->mu);
    while (d->q_head) {
        devllm_job *j = d->q_head;
        d->q_head = j->next;
        j->done = 1;
        job_put_locked(j);
    }
    if (d->latest)
        job_put_locked(d->latest);
    pthread_mutex_unlock(&d->mu);
    if (d->be.destroy)
        d->be.destroy(d->be.impl);
    free(d);
}

devllm_job *devllm_submit(devllm *d, const char *prompt, size_t len)
{
    if (len > MAX_PROMPT)
        len = MAX_PROMPT;
    devllm_job *j = calloc(1, sizeof *j);
    if (!j)
        return NULL;
    j->prompt = malloc(len + 1);
    if (!j->prompt) {
        free(j);
        return NULL;
    }
    memcpy(j->prompt, prompt, len);
    j->prompt[len] = 0;
    j->prompt_len = len;
    j->d = d;
    j->refs = 3; /* caller + queue + latest */

    pthread_mutex_lock(&d->mu);
    j->id = d->next_id++;
    if (d->stopping) {
        j->done = 1;
        j->refs = 1;
        pthread_mutex_unlock(&d->mu);
        return j;
    }
    if (d->latest)
        job_put_locked(d->latest);
    d->latest = j;
    if (d->q_tail)
        d->q_tail->next = j;
    else
        d->q_head = j;
    d->q_tail = j;
    d->stats.queued++;
    pthread_cond_signal(&d->work_cv);
    pthread_mutex_unlock(&d->mu);
    tlog(d, j->id, "queued", 0);
    return j;
}

devllm_job *devllm_latest(devllm *d)
{
    pthread_mutex_lock(&d->mu);
    devllm_job *j = d->latest;
    if (j)
        j->refs++;
    pthread_mutex_unlock(&d->mu);
    return j;
}

ssize_t devllm_job_read(devllm_job *j, uint64_t off, char *buf, size_t n, int nonblock)
{
    devllm *d = j->d;
    pthread_mutex_lock(&d->mu);
    while (off >= j->out_len && !j->done && !d->stopping) {
        if (nonblock) {
            pthread_mutex_unlock(&d->mu);
            return -EAGAIN;
        }
        pthread_cond_wait(&d->out_cv, &d->mu);
    }
    ssize_t r = 0;
    if (off < j->out_len) {
        size_t avail = j->out_len - (size_t)off;
        r = (ssize_t)(avail < n ? avail : n);
        memcpy(buf, j->out + off, (size_t)r);
    }
    pthread_mutex_unlock(&d->mu);
    return r;
}

void devllm_get_stats(devllm *d, devllm_stats_t *out)
{
    pthread_mutex_lock(&d->mu);
    *out = d->stats;
    pthread_mutex_unlock(&d->mu);
}

/* --- sessions --- */
devllm_session *devllm_session_open(devllm *d)
{
    devllm_session *s = calloc(1, sizeof *s);
    if (s)
        s->d = d;
    return s;
}

int devllm_session_write(devllm_session *s, const char *buf, size_t n)
{
    if (s->job) { /* a new prompt after a finished exchange starts over */
        devllm_job_put(s->job);
        s->job = NULL;
        s->off = 0;
    }
    if (s->prompt_len + n > MAX_PROMPT)
        return -EFBIG;
    if (s->prompt_len + n > s->prompt_cap) {
        size_t nc = s->prompt_cap ? s->prompt_cap : 256;
        while (nc < s->prompt_len + n)
            nc *= 2;
        char *p = realloc(s->prompt, nc);
        if (!p)
            return -ENOMEM;
        s->prompt = p;
        s->prompt_cap = nc;
    }
    memcpy(s->prompt + s->prompt_len, buf, n);
    s->prompt_len += n;
    return (int)n;
}

static void session_flush_prompt(devllm_session *s)
{
    if (s->prompt_len == 0)
        return;
    devllm_job *j = devllm_submit(s->d, s->prompt, s->prompt_len);
    s->prompt_len = 0;
    if (s->job)
        devllm_job_put(s->job);
    s->job = j;
    s->off = 0;
}

ssize_t devllm_session_read(devllm_session *s, char *buf, size_t n, int nonblock)
{
    session_flush_prompt(s);
    if (!s->job) {
        s->job = devllm_latest(s->d);
        s->off = 0;
        if (!s->job)
            return 0; /* nothing has ever been asked: EOF */
    }
    ssize_t r = devllm_job_read(s->job, s->off, buf, n, nonblock);
    if (r > 0)
        s->off += (uint64_t)r;
    return r;
}

void devllm_session_close(devllm_session *s)
{
    if (!s)
        return;
    session_flush_prompt(s); /* write-only clients: fire and forget */
    devllm_job_put(s->job);
    free(s->prompt);
    free(s);
}

/* --- fake backend for tests --- */
static int fake_generate(void *impl, const char *prompt, int max_tokens, llm_emit_fn emit, void *user)
{
    unsigned delay = (unsigned)(uintptr_t)impl;
    static const char *words[] = { "Joint", " servo", " nominal.", " You", " said:", " " };
    int n = 0;
    for (size_t i = 0; i < sizeof words / sizeof *words && n < max_tokens; i++, n++) {
        if (emit(user, words[i], strlen(words[i])))
            return n;
        if (delay)
            usleep(delay);
    }
    size_t pl = strlen(prompt);
    if (n < max_tokens && pl) {
        emit(user, prompt, pl);
        n++;
    }
    return n;
}

llm_backend_t llm_fake_backend(unsigned word_delay_us)
{
    llm_backend_t b = { "fake", (void *)(uintptr_t)word_delay_us, fake_generate, NULL, NULL };
    return b;
}
