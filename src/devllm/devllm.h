/*
 * devllm.h - OS-independent core of the /dev/llm service.
 *
 * Protocol (identical on QNX and Linux):
 *   - A client opens the device, writes a prompt (any number of writes), then
 *     reads. The first read submits the prompt; reads then stream the model's
 *     output as it is generated and return 0 (EOF) when generation ends.
 *   - If a writer closes without reading, its prompt is submitted anyway and
 *     becomes the "latest" job. A client that opens and reads without writing
 *     attaches to the latest job and streams it from the beginning. So
 *         echo "hello" > /dev/llm ; cat /dev/llm
 *     works from a shell.
 *   - One generator thread runs jobs in FIFO order (a llama context is not
 *     thread safe); any number of readers can block concurrently.
 *
 * Front ends:
 *   frontend_resmgr.c : QNX resource manager at /dev/llm (iofunc/resmgr_attach)
 *   frontend_sock.c   : Linux stand-in on a unix socket (same semantics, with
 *                       shutdown(SHUT_WR) playing the role of "first read")
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef CT_DEVLLM_H
#define CT_DEVLLM_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Called by a backend for every generated piece of text. Return nonzero to stop. */
typedef int (*llm_emit_fn)(void *user, const char *piece, size_t len);

typedef struct {
    const char *name;
    void *impl;
    /* Generate a reply to `prompt`; returns tokens generated or -1. */
    int (*generate)(void *impl, const char *prompt, int max_tokens, llm_emit_fn emit, void *user);
    void (*destroy)(void *impl);
} llm_backend_t;

/* A trivial backend for tests: echoes a canned reply word by word with a delay. */
llm_backend_t llm_fake_backend(unsigned word_delay_us);

typedef struct devllm devllm;
typedef struct devllm_job devllm_job;
typedef struct devllm_session devllm_session;

/*
 * token_log (may be NULL) receives "t_ns,job,event,count" rows: event is
 * queued/start/token/end. The RT analyzer overlays these on latency plots.
 */
devllm *devllm_create(llm_backend_t backend, int max_tokens, FILE *token_log);
void devllm_destroy(devllm *d);

/* Low-level job API. Returned jobs carry one reference; release with put. */
devllm_job *devllm_submit(devllm *d, const char *prompt, size_t len);
devllm_job *devllm_latest(devllm *d);
void devllm_job_put(devllm_job *j);
/* Read output at offset. Blocks until data or completion unless nonblock.
 * Returns bytes read, 0 at end of output, -EAGAIN if nonblock and no data yet. */
ssize_t devllm_job_read(devllm_job *j, uint64_t off, char *buf, size_t n, int nonblock);
uint64_t devllm_job_id(const devllm_job *j);

/* Session API: one per open file descriptor / connection. */
devllm_session *devllm_session_open(devllm *d);
int devllm_session_write(devllm_session *s, const char *buf, size_t n);
/* Reads at the session's own offset. Same return values as devllm_job_read. */
ssize_t devllm_session_read(devllm_session *s, char *buf, size_t n, int nonblock);
void devllm_session_close(devllm_session *s);

/* Counters for status output. */
typedef struct {
    uint64_t jobs_done;
    uint64_t tokens;
    uint64_t gen_ns;
    int queued;
    int busy;
} devllm_stats_t;
void devllm_get_stats(devllm *d, devllm_stats_t *out);

#ifdef __cplusplus
}
#endif
#endif
