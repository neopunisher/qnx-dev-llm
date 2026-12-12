# qnx-run1: QNX 8.0 guest, untuned host (kept for comparison)

Dec 12, 2026, 16:12–16:27 UTC, 300 s per case. This run used the same image, binaries and script as `../qnx-run2/`, with one difference: the 4 vCPUs floated across host cores 8–11 (`--cpuset-cpus 8-11` only), with QEMU's default halt behaviour (no `-overcommit cpu-pm=on`, no per-vCPU pinning).

| case | cycles | late | skipped | wake p99.9 | wake max |
|---|---:|---:|---:|---:|---:|
| A: servo alone | 299,758 | 426 | 242 | 349 µs | 1,002 µs |
| B: + LLM on cpu1–3 | 297,378 | 4,415 | 2,622 | 886 µs | 3,874 µs |
| C: + LLM on all 4 CPUs | 299,688 | 673 | 312 | 534 µs | 1,046 µs |

In this run B came out worse than C. In B, cpu0 is idle between servo cycles, so its vCPU halts and has to be woken by the host. In C, a llama.cpp thread keeps cpu0 busy. `../qnx-run2/README.md` explains the cause and the fix. LLM throughput: 47.5 tok/s overall in B (3 threads) and about 50 in C (4 threads).

Chart: `jitter.png`. rtstat output: `rtstat-report.txt`, `table.md`, `*.svg`.
