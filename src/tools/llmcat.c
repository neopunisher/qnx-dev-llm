/*
 * llmcat - ask /dev/llm a question and stream the answer to stdout.
 *
 *   llmcat [-d PATH] [-t] "prompt..."     (prompt from argv, or stdin if none)
 *
 * Works unchanged on both targets: if PATH is a unix socket (the Linux
 * stand-in) it connects and half-closes; otherwise it open()s the device
 * O_RDWR, write()s the prompt and read()s until EOF (QNX resource manager).
 * -t prints time-to-first-token and tokens/s-ish stats to stderr.
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifdef __QNXNTO__
#define DEFAULT_PATH "/dev/llm"
#else
#define DEFAULT_PATH "/tmp/devllm.sock"
#endif

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int write_all(int fd, const char *p, size_t n)
{
    while (n) {
        ssize_t w = write(fd, p, n);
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

int main(int argc, char **argv)
{
    const char *path = getenv("DEVLLM") ? getenv("DEVLLM") : DEFAULT_PATH;
    int timing = 0, o;
    while ((o = getopt(argc, argv, "d:th")) != -1) {
        if (o == 'd')
            path = optarg;
        else if (o == 't')
            timing = 1;
        else {
            fprintf(stderr, "usage: %s [-d path] [-t] [prompt...]\n", argv[0]);
            return o == 'h' ? 0 : 2;
        }
    }

    /* gather prompt */
    char *prompt = NULL;
    size_t plen = 0;
    if (optind < argc) {
        for (int i = optind; i < argc; i++)
            plen += strlen(argv[i]) + 1;
        prompt = calloc(1, plen + 1);
        for (int i = optind; i < argc; i++) {
            strcat(prompt, argv[i]);
            if (i + 1 < argc)
                strcat(prompt, " ");
        }
        plen = strlen(prompt);
    } else if (!isatty(0)) {
        size_t cap = 0;
        char buf[4096];
        ssize_t r;
        while ((r = read(0, buf, sizeof buf)) > 0) {
            if (plen + (size_t)r + 1 > cap) {
                cap = (plen + (size_t)r + 1) * 2;
                prompt = realloc(prompt, cap);
            }
            memcpy(prompt + plen, buf, (size_t)r);
            plen += (size_t)r;
        }
    }

    struct stat st;
    int is_sock = stat(path, &st) == 0 && S_ISSOCK(st.st_mode);
    int fd;
    if (is_sock) {
        fd = socket(AF_UNIX, SOCK_STREAM, 0);
        struct sockaddr_un a;
        memset(&a, 0, sizeof a);
        a.sun_family = AF_UNIX;
        strncpy(a.sun_path, path, sizeof a.sun_path - 1);
        if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
            perror(path);
            return 1;
        }
    } else {
        fd = open(path, plen ? O_RDWR : O_RDONLY);
        if (fd < 0) {
            perror(path);
            return 1;
        }
    }

    double t0 = now_s(), t_first = 0;
    if (plen && write_all(fd, prompt, plen) != 0) {
        perror("write");
        return 1;
    }
    if (is_sock)
        shutdown(fd, SHUT_WR);

    char buf[4096];
    ssize_t r;
    size_t total = 0;
    while ((r = read(fd, buf, sizeof buf)) > 0) {
        if (!t_first)
            t_first = now_s();
        fwrite(buf, 1, (size_t)r, stdout);
        fflush(stdout);
        total += (size_t)r;
    }
    putchar('\n');
    close(fd);
    if (timing) {
        double t1 = now_s();
        fprintf(stderr, "[llmcat] first byte after %.3fs, %zu bytes in %.3fs\n",
                t_first ? t_first - t0 : 0.0, total, t1 - t0);
    }
    free(prompt);
    return r < 0 ? 1 : 0;
}
