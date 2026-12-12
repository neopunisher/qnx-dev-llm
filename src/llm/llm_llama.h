/* SPDX-License-Identifier: MIT */
#ifndef CT_LLM_LLAMA_H
#define CT_LLM_LLAMA_H

#include "../devllm/devllm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *model_path;
    int n_threads;          /* llama.cpp CPU threads */
    int n_ctx;              /* context length */
    float temperature;      /* 0 = greedy */
    const char *system_prompt;
    int verbose;            /* pass llama.cpp logs through */
    int n_parallel;         /* concurrent replies (continuous batching); <= 1 = one at a time */
    int flash_attn;         /* 1 on, 0 off, -1 llama.cpp default (auto) */
} llm_llama_cfg_t;

/* Load the model. Returns 0 and fills *out on success. */
int llm_llama_backend(const llm_llama_cfg_t *cfg, llm_backend_t *out);

#ifdef __cplusplus
}
#endif
#endif
