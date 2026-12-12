/*
 * devllm - serve a local LLM as a file: write a prompt, read tokens back.
 *
 *   QNX:   devllm --model /data/llm/model.gguf            -> /dev/llm
 *   Linux: devllm --model m.gguf --path /tmp/devllm.sock  -> unix socket stand-in
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../platform/platform.h"
#include "devllm.h"
#include "frontend.h"
#ifdef CT_WITH_LLAMA
#include "../llm/llm_llama.h"
#endif

static const char *DEFAULT_SYSTEM =
    "You are the operator assistant built into a robot arm controller. "
    "Answer in at most three short sentences.";

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [options]\n"
            "  --path P          where to serve (default %s)\n"
            "  --model FILE      GGUF model for llama.cpp\n"
            "  --fake            use the built-in fake generator (no model)\n"
            "  --threads N       llama.cpp threads (default: cpus-1)\n"
            "  --ctx N           context length (default 2048)\n"
            "  --max-tokens N    tokens per reply (default 128)\n"
            "  --temp T          sampling temperature, 0 = greedy (default 0)\n"
            "  --system TEXT     system prompt\n"
            "  --avoid-cpu N     keep all LLM threads off CPU N (the control core); -1 = no fence\n"
            "  --token-log FILE  CSV of token timestamps for the latency analyzer\n"
            "  --parallel N      serve up to N replies at once (continuous batching; default 1)\n"
            "  --flash-attn 0|1  force flash attention off/on (default: llama.cpp auto)\n"
            "  --verbose         show llama.cpp logs\n",
            argv0, frontend_default_path());
}

int main(int argc, char **argv)
{
    const char *path = frontend_default_path();
    const char *model = NULL, *token_log_path = NULL, *system_prompt = DEFAULT_SYSTEM;
    int fake = 0, threads = 0, ctx = 2048, max_tokens = 128, avoid_cpu = 0, verbose = 0, parallel = 1, flash = -1;
    float temp = 0.0f;

    static const struct option opts[] = {
        { "path", required_argument, 0, 'p' },      { "model", required_argument, 0, 'm' },
        { "fake", no_argument, 0, 'f' },            { "threads", required_argument, 0, 't' },
        { "ctx", required_argument, 0, 'c' },       { "max-tokens", required_argument, 0, 'n' },
        { "temp", required_argument, 0, 'T' },      { "system", required_argument, 0, 's' },
        { "avoid-cpu", required_argument, 0, 'a' }, { "token-log", required_argument, 0, 'l' },
        { "verbose", no_argument, 0, 'v' },         { "help", no_argument, 0, 'h' },
        { "parallel", required_argument, 0, 'P' },  { "flash-attn", required_argument, 0, 'F' },
        { 0, 0, 0, 0 },
    };
    int o;
    while ((o = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        switch (o) {
        case 'p': path = optarg; break;
        case 'm': model = optarg; break;
        case 'f': fake = 1; break;
        case 't': threads = atoi(optarg); break;
        case 'c': ctx = atoi(optarg); break;
        case 'n': max_tokens = atoi(optarg); break;
        case 'T': temp = (float)atof(optarg); break;
        case 's': system_prompt = optarg; break;
        case 'a': avoid_cpu = atoi(optarg); break;
        case 'l': token_log_path = optarg; break;
        case 'v': verbose = 1; break;
        case 'P': parallel = atoi(optarg); break;
        case 'F': flash = atoi(optarg); break;
        default: usage(argv[0]); return o == 'h' ? 0 : 2;
        }
    }

    int ncpu = plat_num_cpus();
    if (avoid_cpu >= 0 && ncpu > 1) {
        uint64_t mask = (ncpu >= 64 ? ~0ull : ((1ull << ncpu) - 1)) & ~(1ull << avoid_cpu);
        if (plat_restrict_cpus_inherit(mask) == 0)
            fprintf(stderr, "[devllm] LLM threads fenced off cpu%d (mask 0x%llx)\n", avoid_cpu,
                    (unsigned long long)mask);
    }
    if (threads <= 0)
        threads = ncpu > 1 ? ncpu - 1 : 1;

    llm_backend_t be;
    if (fake || !model) {
        if (!fake)
            fprintf(stderr, "[devllm] no --model given, using the fake generator\n");
        be = llm_fake_backend(20000);
    } else {
#ifdef CT_WITH_LLAMA
        llm_llama_cfg_t lc = { model, threads, ctx, temp, system_prompt, verbose, parallel, flash };
        if (llm_llama_backend(&lc, &be) != 0)
            return 1;
        fprintf(stderr, "[devllm] loaded %s (threads=%d ctx=%d parallel=%d)\n", model, threads, ctx, parallel);
#else
        (void)temp;
        (void)verbose;
        (void)system_prompt;
        (void)ctx;
        (void)flash;
        fprintf(stderr, "[devllm] built without llama.cpp; use --fake\n");
        return 1;
#endif
    }

    FILE *tl = NULL;
    if (token_log_path) {
        tl = fopen(token_log_path, "w");
        if (!tl)
            perror(token_log_path);
        else
            setvbuf(tl, NULL, _IOLBF, 0);
    }
    devllm *d = devllm_create_parallel(be, max_tokens, parallel, tl);
    if (!d)
        return 1;
    int rc = frontend_run(d, path);
    devllm_destroy(d);
    if (tl)
        fclose(tl);
    return rc;
}
