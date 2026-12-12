/*
 * llm_llama.cpp - llama.cpp-backed generator for the /dev/llm service.
 *
 * Uses only the public C API in llama.h (checked against llama.cpp c5023daf6).
 * Each job is a fresh single-turn chat: system prompt + user prompt, formatted
 * with the model's own chat template, KV cache cleared between jobs. With
 * n_parallel > 1, run_batched() serves several jobs at once (continuous batching).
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
    int n_batch = 1024;
    float temperature = 0.0f;
    int n_ctx_seq = 2048; /* context per sequence */
};

llama_sampler *make_sampler(float temperature)
{
    llama_sampler_chain_params sp = llama_sampler_chain_default_params();
    llama_sampler *smpl = llama_sampler_chain_init(sp);
    if (temperature <= 0.0f) {
        llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
    } else {
        llama_sampler_chain_add(smpl, llama_sampler_init_top_k(40));
        llama_sampler_chain_add(smpl, llama_sampler_init_top_p(0.95f, 1));
        llama_sampler_chain_add(smpl, llama_sampler_init_temp(temperature));
        llama_sampler_chain_add(smpl, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));
    }
    return smpl;
}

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
    int n_ctx = m->n_ctx_seq;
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

/* ---- continuous batching ---------------------------------------------------
 * One slot per sequence id. Each step is a single llama_decode() holding one
 * token for every generating slot plus the whole prompt of every slot that
 * just joined, so each weight read from memory serves all active replies and
 * a new prompt never stalls the others with a decode call of its own. */
struct slot_t {
    void *user = nullptr;
    std::vector<llama_token> prompt; /* pending prompt tokens (prefill this step) */
    int n_past = 0;
    int produced = 0;
    int max_tokens = 0;
    int i_batch = -1;          /* row of this slot's logits in the last decode */
    llama_token next = 0;      /* token to feed in the next step */
    llama_sampler *smpl = nullptr;
    bool active = false;
};

/* Tokenize a prompt into the slot. Returns false if it doesn't fit. */
bool slot_load(impl_t *m, slot_t &sl, int seq, const char *prompt, int max_tokens)
{
    std::string text = format_prompt(m, prompt);
    int n_prompt = -llama_tokenize(m->vocab, text.c_str(), (int32_t)text.size(), nullptr, 0, true, true);
    if (n_prompt <= 0 || n_prompt + 1 >= m->n_ctx_seq || n_prompt > m->n_batch / 2)
        return false;
    sl.prompt.resize((size_t)n_prompt);
    if (llama_tokenize(m->vocab, text.c_str(), (int32_t)text.size(), sl.prompt.data(), n_prompt, true, true) < 0)
        return false;
    llama_memory_seq_rm(llama_get_memory(m->ctx), seq, -1, -1);
    llama_sampler_reset(sl.smpl);
    sl.n_past = 0;
    sl.produced = 0;
    sl.max_tokens = max_tokens < m->n_ctx_seq - n_prompt - 1 ? max_tokens : m->n_ctx_seq - n_prompt - 1;
    return true;
}

int run_batched(void *vimpl, int max_seqs, int max_tokens, const llm_batch_io_t *io)
{
    impl_t *m = static_cast<impl_t *>(vimpl);
    int n_seq = (int)llama_n_seq_max(m->ctx);
    if (max_seqs > n_seq)
        max_seqs = n_seq;
    std::vector<slot_t> slots((size_t)max_seqs);
    for (auto &sl : slots)
        sl.smpl = make_sampler(m->temperature);
    llama_batch b = llama_batch_init(m->n_batch, 0, 1);
    char piece[256];
    int n_active = 0;
    bool stopping = false;

    auto finish = [&](slot_t &sl) {
        io->done(io->ctx, sl.user, sl.produced);
        sl.active = false;
        sl.user = nullptr;
        sl.prompt.clear();
        n_active--;
    };
    /* Emit sl.next as output; returns false when the slot is finished. */
    auto emit_next = [&](slot_t &sl) -> bool {
        if (llama_vocab_is_eog(m->vocab, sl.next) || sl.produced >= sl.max_tokens)
            return false;
        int n = llama_token_to_piece(m->vocab, sl.next, piece, (int32_t)sizeof piece, 0, false);
        sl.produced++;
        if (n > 0 && io->emit(sl.user, piece, (size_t)n))
            return false;
        return sl.produced < sl.max_tokens;
    };
    auto add = [&](llama_token t, int pos, int seq, bool logits) {
        int k = b.n_tokens++;
        b.token[k] = t;
        b.pos[k] = pos;
        b.n_seq_id[k] = 1;
        b.seq_id[k][0] = seq;
        b.logits[k] = logits;
        return k;
    };

    for (;;) {
        /* admit new work into free slots */
        for (int s = 0; s < max_seqs && !stopping; s++) {
            slot_t &sl = slots[(size_t)s];
            if (sl.active)
                continue;
            void *user = nullptr;
            const char *prompt = io->next(io->ctx, n_active == 0, &user);
            if (!prompt) {
                if (n_active == 0)
                    stopping = true;
                break;
            }
            sl.user = user;
            sl.active = true;
            n_active++;
            if (!slot_load(m, sl, s, prompt, max_tokens)) {
                static const char msg[] = "[prompt too long for context]";
                io->emit(user, msg, sizeof msg - 1);
                finish(sl);
            }
        }
        if (stopping && n_active == 0)
            break;
        if (n_active == 0)
            continue;

        /* one decode: a token per generating slot, plus prompts that fit */
        b.n_tokens = 0;
        int budget = m->n_batch; /* llama_decode() refuses more than n_batch tokens */
        for (int s = 0; s < max_seqs; s++) {
            slot_t &sl = slots[(size_t)s];
            sl.i_batch = -1;
            if (sl.active && sl.prompt.empty())
                sl.i_batch = add(sl.next, sl.n_past++, s, true);
        }
        budget -= b.n_tokens;
        for (int s = 0; s < max_seqs; s++) {
            slot_t &sl = slots[(size_t)s];
            int n = (int)sl.prompt.size();
            if (!sl.active || n == 0 || n > budget)
                continue;
            for (int i = 0; i < n; i++)
                sl.i_batch = add(sl.prompt[(size_t)i], i, s, i == n - 1);
            sl.n_past = n;
            budget -= n;
            sl.prompt.clear();
            sl.produced = -1; /* marks "first token comes from this decode" */
        }
        if (llama_decode(m->ctx, b) != 0) {
            for (auto &sl : slots)
                if (sl.active)
                    finish(sl);
            continue;
        }
        for (auto &sl : slots) {
            if (!sl.active || sl.i_batch < 0)
                continue;
            if (sl.produced < 0)
                sl.produced = 0;
            sl.next = llama_sampler_sample(sl.smpl, m->ctx, sl.i_batch);
            if (!emit_next(sl))
                finish(sl);
        }
    }
    llama_batch_free(b);
    for (auto &sl : slots)
        llama_sampler_free(sl.smpl);
    return 0;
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
    int n_par = cfg->n_parallel > 0 ? cfg->n_parallel : 1;
    m->n_ctx_seq = cfg->n_ctx > 0 ? cfg->n_ctx : 2048;
    m->temperature = cfg->temperature;
    cp.n_ctx = (uint32_t)(m->n_ctx_seq * n_par); /* each sequence gets n_ctx */
    cp.n_seq_max = (uint32_t)n_par;
    cp.kv_unified = false;
    cp.n_batch = (uint32_t)m->n_batch;
    if (cfg->flash_attn >= 0)
        cp.flash_attn_type = cfg->flash_attn ? LLAMA_FLASH_ATTN_TYPE_ENABLED : LLAMA_FLASH_ATTN_TYPE_DISABLED;
    cp.n_threads = cfg->n_threads > 0 ? cfg->n_threads : 4;
    cp.n_threads_batch = cp.n_threads;
    cp.no_perf = true;
    m->ctx = llama_init_from_model(m->model, cp);
    if (!m->ctx) {
        fprintf(stderr, "[llm] failed to create context\n");
        destroy(m);
        return -1;
    }

    m->smpl = make_sampler(cfg->temperature);

    out->name = "llama.cpp";
    out->impl = m;
    out->generate = generate;
    out->run_batched = n_par > 1 ? run_batched : nullptr;
    out->destroy = destroy;
    return 0;
}
