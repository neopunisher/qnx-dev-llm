/*
 * frontend_sock.c - Linux stand-in for the /dev/llm resource manager.
 *
 * Without root there is no CUSE, so the same protocol is served on a unix
 * stream socket. One connection == one open() of /dev/llm:
 *   client writes the prompt, then shutdown(SHUT_WR)  ~  first read() on QNX
 *   server streams generated text, then closes        ~  read() returns 0
 *   client connects and immediately shuts down        ~  `cat /dev/llm`
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include "frontend.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }

const char *frontend_default_path(void) { return "/tmp/devllm.sock"; }

typedef struct {
    devllm *d;
    int fd;
} conn_t;

static int write_all(int fd, const char *p, size_t n)
{
    while (n) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static void *conn_main(void *arg)
{
    conn_t *c = arg;
    devllm_session *s = devllm_session_open(c->d);
    char buf[4096];
    for (;;) { /* prompt until the client half-closes */
        ssize_t r = recv(c->fd, buf, sizeof buf, 0);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            break;
        if (devllm_session_write(s, buf, (size_t)r) < 0)
            break;
    }
    for (;;) {
        ssize_t r = devllm_session_read(s, buf, sizeof buf, 0);
        if (r <= 0)
            break;
        if (write_all(c->fd, buf, (size_t)r) != 0)
            break; /* client went away; the job keeps running for other readers */
    }
    devllm_session_close(s);
    close(c->fd);
    free(c);
    return NULL;
}

int frontend_run(devllm *d, const char *path)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sig; /* no SA_RESTART: poll() returns EINTR */
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    int lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (lfd < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof addr.sun_path) {
        fprintf(stderr, "socket path too long\n");
        return 1;
    }
    strcpy(addr.sun_path, path);
    unlink(path);
    if (bind(lfd, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(lfd, 16) != 0) {
        perror(path);
        return 1;
    }
    fprintf(stderr, "[devllm] serving on unix socket %s (Linux stand-in for /dev/llm)\n", path);

    while (!g_stop) {
        struct pollfd p = { .fd = lfd, .events = POLLIN };
        int pr = poll(&p, 1, 500);
        if (pr <= 0)
            continue;
        int fd = accept(lfd, NULL, NULL);
        if (fd < 0)
            continue;
        conn_t *c = malloc(sizeof *c);
        if (!c) {
            close(fd);
            continue;
        }
        c->d = d;
        c->fd = fd;
        pthread_t t;
        if (pthread_create(&t, NULL, conn_main, c) != 0) {
            close(fd);
            free(c);
            continue;
        }
        pthread_detach(t);
    }
    close(lfd);
    unlink(path);
    fprintf(stderr, "[devllm] stopped\n");
    return 0;
}
