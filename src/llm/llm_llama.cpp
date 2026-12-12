/*
 * llm_llama.cpp - llama.cpp-backed generator for the /dev/llm service.
 *
 * Uses only the public C API in llama.h (checked against llama.cpp c5023daf6).
 * Each job is a fresh single-turn chat: system prompt + user prompt, formatted
 * with the model's own chat template, KV cache cleared between jobs.
 *
 * SPDX-License-Identifier: MIT
 */
#include "llm_llama.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "llama.h"

namespace {

struct impl_t {
    llama_model *model = nullptr;
    llama_context *ctx = nullptr;
    const llama_vocab *vocab = nullptr;
    llama_sampler *smpl = nullptr;
    std::string system_prompt;
    const char *tmpl = nullptr;
    int n_batch = 512;
};

void quiet_log(enum ggml_log_level level, const char *text, void *)
{
    if (level >= GGML_LOG_LEVEL_ERROR)
        fputs(text, stderr);
}

std::string format_prompt(impl_t *m, const char *user)
{
    llama_chat_message msgs[2];
    size_t n = 0;
    if (!m->system_prompt.empty())
        msgs[n++] = { "system", m->system_prompt.c_str() };
    msgs[n++] = { "user", user };
    std::vector<char> buf(4096 + std::strlen(user) * 2 + m->system_prompt.size() * 2);
    int len = llama_chat_apply_template(m->tmpl, msgs, n, true, buf.data(), (int32_t)buf.size());
    if (len > (int)buf.size()) {
        buf.resize((size_t)len + 1);
        len = llama_chat_apply_template(m->tmpl, msgs, n, true, buf.data(), (int32_t)buf.size());
    }
    if (len < 0) /* no usable template: plain text */
        return m->system_prompt + "\n\n" + user + "\n";
    return std::string(buf.data(), (size_t)len);
}

int generate(void *vimpl, const char *prompt, int max_tokens, llm_emit_fn emit, void *user)
{
    impl_t *m = static_cast<impl_t *>(vimpl);
    std::string text = format_prompt(m, prompt);

    int n_prompt = -llama_tokenize(m->vocab, text.c_str(), (int32_t)text.size(), nullptr, 0, true, true);
    std::vector<llama_token> toks((size_t)n_prompt);
    if (llama_tokenize(m->vocab, text.c_str(), (int32_t)text.size(), toks.data(), n_prompt, true, true) < 0)
        return -1;
    int n_ctx = (int)llama_n_ctx(m->ctx);
    if (n_prompt + 1 >= n_ctx) {
        static const char msg[] = "[prompt too long for context]";
        emit(user, msg, sizeof msg - 1);
        return 0;
    }
    if (max_tokens > n_ctx - n_prompt - 1)
        max_tokens = n_ctx - n_prompt - 1;

    llama_memory_clear(llama_get_memory(m->ctx), true);
    llama_sampler_reset(m->smpl);

    /* prompt processing in n_batch chunks */
    for (int i = 0; i < n_prompt; i += m->n_batch) {
        int n = n_prompt - i < m->n_batch ? n_prompt - i : m->n_batch;
        llama_batch b = llama_batch_get_one(toks.data() + i, n);
        if (llama_decode(m->ctx, b) != 0)
            return -1;
    }

    int produced = 0;
    char piece[256];
    while (produced < max_tokens) {
        llama_token t = llama_sampler_sample(m->smpl, m->ctx, -1);
        if (llama_vocab_is_eog(m->vocab, t))
            break;
        int n = llama_token_to_piece(m->vocab, t, piece, (int32_t)sizeof piece, 0, false);
        produced++;
        if (n > 0 && emit(user, piece, (size_t)n))
            break;
        llama_batch b = llama_batch_get_one(&t, 1);
        if (llama_decode(m->ctx, b) != 0)
            break;
    }
    return produced;
}

void destroy(void *vimpl)
{
    impl_t *m = static_cast<impl_t *>(vimpl);
    if (m->smpl)
        llama_sampler_free(m->smpl);
    if (m->ctx)
        llama_free(m->ctx);
    if (m->model)
        llama_model_free(m->model);
    llama_backend_free();
    delete m;
}

} // namespace

extern "C" int llm_llama_backend(const llm_llama_cfg_t *cfg, llm_backend_t *out)
{
    if (!cfg->verbose)
        llama_log_set(quiet_log, nullptr);
    llama_backend_init();

    auto *m = new impl_t;
    m->system_prompt = cfg->system_prompt ? cfg->system_prompt : "";

    llama_model_params mp = llama_model_default_params();
    mp.n_gpu_layers = 0;
    m->model = llama_model_load_from_file(cfg->model_path, mp);
    if (!m->model) {
        fprintf(stderr, "[llm] failed to load %s\n", cfg->model_path);
        destroy(m);
        return -1;
    }
    m->vocab = llama_model_get_vocab(m->model);
    m->tmpl = llama_model_chat_template(m->model, nullptr);

    llama_context_params cp = llama_context_default_params();
    cp.n_ctx = (uint32_t)(cfg->n_ctx > 0 ? cfg->n_ctx : 2048);
    cp.n_batch = (uint32_t)m->n_batch;
    cp.n_threads = cfg->n_threads > 0 ? cfg->n_threads : 4;
    cp.n_threads_batch = cp.n_threads;
    cp.no_perf = true;
    m->ctx = llama_init_from_model(m->model, cp);
    if (!m->ctx) {
        fprintf(stderr, "[llm] failed to create context\n");
        destroy(m);
        return -1;
    }

    llama_sampler_chain_params sp = llama_sampler_chain_default_params();
    m->smpl = llama_sampler_chain_init(sp);
    if (cfg->temperature <= 0.0f) {
        llama_sampler_chain_add(m->smpl, llama_sampler_init_greedy());
    } else {
        llama_sampler_chain_add(m->smpl, llama_sampler_init_top_k(40));
        llama_sampler_chain_add(m->smpl, llama_sampler_init_top_p(0.95f, 1));
        llama_sampler_chain_add(m->smpl, llama_sampler_init_temp(cfg->temperature));
        llama_sampler_chain_add(m->smpl, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));
    }

    out->name = "llama.cpp";
    out->impl = m;
    out->generate = generate;
    out->destroy = destroy;
    return 0;
}
