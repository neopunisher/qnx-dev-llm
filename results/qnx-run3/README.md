# qnx-run3: throughput mode (16 concurrent streams)

> Superseded by [`qnx-run4`](../qnx-run4/README.md). The extra misses below came from the container's cgroup CPU weight, not from memory bandwidth. With the weight raised, B had 5 late cycles and A had 0.

Dec 12, 2026, ~19:00 UTC, on the dev host (AMD Ryzen 9 3900X), the same host as `qnx-run2`. This run answers one question: what does isolation cost once the LLM is pushed hard for throughput?

![servo wake latency with 16 LLM streams](jitter.png)

## What changed from qnx-run2

| | qnx-run2 (headline) | qnx-run3 (this run) |
|---|---|---|
| vCPUs | 4 (`llm` cluster = cpu1–3) | 7 (`llm` cluster = cpu1–6, image built with `--clusters=llm:0x7e`) |
| host pinning | vCPUs on host cores 8–10, servo vCPU on 11 | `QNX_SMP=7 QNX_CPUSET=3-8,11 QNX_RT_CORE=11`: LLM vCPUs on host cores 3–8, servo vCPU alone in its own L3 complex (core 11, nice −20) |
| model | Qwen2.5-0.5B q4_k_m | same model, q4_0 (faster with llama.cpp's x86 repacking) |
| devllm | one reply at a time | `--parallel 16`: continuous batching, one `llama_decode` per step for every active reader |
| load | 1 `llmcat` loop | 16 `llmcat` loops, fenced into the `llm` cluster with `on -c llm` |
| threads B / C | 3 / 4 | 6 / 7 |

Command: `PARALLEL=16 sh qnx-demo.sh /data/home/root /dev/shmem/q4_0.gguf 300 /dev/shmem/qnx-run3`.

## Throughput (from the token logs, `tools/tokrate.py`)

Aggregate tok/s = every generated token across all streams ÷ wall time between the first and last token. The run2 figures are recomputed with the same tool, so the two are comparable.

| case | replies | tokens | aggregate tok/s | TTFT median / p90 |
|---|---:|---:|---:|---:|
| run2 B (1 stream, 3 threads) | 303 | 13,608 | 45.0 | 223 / 241 ms |
| **run3 B (16 streams, 6 threads, fenced)** | 911 | 47,555 | **157.1 (3.5×)** | 275 / 854 ms |
| run3 C (16 streams, 7 threads, unfenced) | 528 | 67,127 | 221.7 | 1,123 / 1,250 ms |

A single stream doesn't get 3× faster. Decode for one stream is memory-bandwidth bound at about 55–70 tok/s on this machine, in the guest and on the host alike. The multiple comes from batching many readers into each forward pass. Sweep (40 s each, 7 vCPUs, q4_0, 6 threads): 1 stream 67.8, 8 streams 145–151, 16 streams 153–161, 32 streams 174 tok/s.

## Isolation: B is no longer equal to A

| case | cycles | late | skipped | wake p50 | wake p99 | wake p99.9 | wake max | arm error max |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| A: servo alone | 299,982 | **29** | 18 | 48.1 µs | 54 µs | 64.9 µs | 933 µs | 1.25 mm |
| B: + 16 streams on cpu1–6 | 299,967 | **52** | 33 | 50.0 µs | 83 µs | 95.7 µs | 985 µs | 2.20 mm |
| C: + 16 streams on all 7 CPUs | 299,932 | **87** | 68 | 47.7 µs | 82 µs | 96.5 µs | 997 µs | 6.31 mm |

- In run2, B matched A (12 against 11 late cycles). Here the fenced LLM adds about 23 late cycles in 300,000 (0.008%), and the p99 and p99.9 rise by about 30 µs. Everything at p99.9 still sits far inside the 500 µs deadline.
- Where they fall in time: 12 of A's 29 late cycles come from a single burst at 260 s, which is host noise. B's late cycles are spread as single misses across the run. With the QNX scheduler keeping every LLM thread off cpu0, our reading is that the extra misses come from contention below the guest: memory bandwidth and the host scheduler, now that six host cores run flat out. The logs can't prove this.
- At 32 streams (60 s check) B had 9 misses against 0 for A, so 16 is the setting we kept.
- The conclusion we draw: QNX's fencing keeps the CPU work off the control core, but at this load the shared memory system leaks through. On real hardware you would budget memory bandwidth too, or run the throughput mode only when the control loop can tolerate it.

## Files

Same layout as `qnx-run2`: `*_summary.txt`, `*_servo.log`, `*_hist.csv`, `*_tokens.csv`, `*_devllm.log`, `table.md`, `rtstat-report.txt`, `env.txt`, `host.txt`, `jitter.png/svg`. Per-cycle CSVs and answers are gitignored as before.
