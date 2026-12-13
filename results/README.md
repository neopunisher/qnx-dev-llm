# Results

## linux-run2: Linux stand-in, Dec 10, 2026 (NOT QNX numbers)

This run proves the **measurement method and tooling**, not the QNX claim. It ran on the dev host (Ubuntu, Linux 7.0, Ryzen 9 3900X, 12 cores). The host was shared: load average was 6 before the run, with another tenant's python process at ~100% of one core.

- `rt_servo`: 1 kHz two-link arm servo, 500 µs deadline, pinned to cpu11, 60 s per scenario. It asked for `SCHED_FIFO` 80 and was **refused** (unprivileged user, `ulimit -r` = 0), so it ran **`SCHED_OTHER`**. Timer slack was set to 1 ns.
- `devllm`: llama.cpp (commit c5023daf6, AVX2, CPU only), model qwen2.5-1.5b-instruct q4_k_m, 11 threads, `nice 10`. It was kept busy back-to-back by a `llmcat` loop, so it was generating ~100% of the time in B and C.
- Regenerate with `scripts/linux-demo.sh build MODEL.gguf 60 results/linux-run2`, then `rtstat report` / `rtstat table` (see `rtstat-report.txt`).

| scenario | cycles | deadline misses | skipped releases | wake p50 | wake p99.9 | wake max | LLM output |
|---|---:|---:|---:|---:|---:|---:|---|
| A: servo alone | 59,914 | **546** | 86 | 2.7 µs | 2,185 µs | 3,483 µs | (idle) |
| B: + LLM fenced off the servo core | 59,835 | **1,685** | 165 | 3.8 µs | 2,483 µs | 6,784 µs | 927 tokens, 39 replies, ~15 tok/s |
| C: + LLM on all cores | 59,677 | **2,190** | 323 | 3.0 µs | 2,882 µs | 10,127 µs | 775 tokens, 33 replies, ~12.5 tok/s |

Worst arm tracking error after the 0.5 s settling period was 1.50 mm (A), 2.23 mm (B) and 3.45 mm (C). Late cycles feed into the plant model, so misses show up as tracking error.

What this shows:
1. The method works end to end: ideal-release accounting, a per-cycle log, generation windows from the token log, SVG timelines (`A_alone.svg`, `B_llm_fenced.svg`, `C_llm_unfenced.svg`) and a comparison table.
2. Without real-time priority, a general-purpose scheduler on a shared box misses deadlines even when the loop runs alone (A). An LLM on every core quadruples the misses, 546 to 2,190 (C), and fencing it off the core helps but does not fix it (B).
3. These are the numbers the QNX runs (M4 in `PLAN.md`) must beat. The QNX claim is **zero additional misses in B and C versus A**, measured inside the guest.

What this does **not** show: anything about QNX. It also says nothing about Linux with `SCHED_FIFO`/PREEMPT_RT, which would do much better than `SCHED_OTHER`. We could not test that without privileges, and claiming otherwise would be dishonest.

Raw per-cycle CSVs (`*_cycles.csv`, ~2.4 MB each) are kept locally but not committed (see `.gitignore`). Histograms, token logs, summaries, devllm logs and the SVGs are committed.

## Smoke test of `/dev/llm` semantics (Linux socket stand-in), Dec 10

Model qwen2.5-0.5b-instruct q4_k_m, 8 threads, LLM fenced off cpu0:

```
$ llmcat -t "In one sentence, why must a robot arm servo loop never miss its deadline?"
A robot arm servo loop must never miss its deadline to ensure precise and timely operations.
[llmcat] first byte after 0.113s, 92 bytes in 0.389s
$ echo "status?" | llmcat          # write-only exchange: prompt submitted on close
$ llmcat </dev/null                # read-only open: streams the latest job (the `cat /dev/llm` case)
I am an operator assistant built into a robot arm controller, designed to assist with ...
[devllm] job 1: 17 tokens in 0.39s (43.8 tok/s)
[devllm] job 2: 24 tokens in 0.40s (60.4 tok/s)
```

## QEMU/KVM in Docker on the dev host, Dec 10

The `qnx-qemu` image (ubuntu:24.04 + qemu-system-x86 8.2.2) runs with `--device /dev/kvm`. `info kvm` reports `kvm support: enabled`, and a diskless VM reaches SeaBIOS/iPXE. QNX 8.0 itself booted and ran in this runner on Dec 12: see `qnx-run2/README.md`.
