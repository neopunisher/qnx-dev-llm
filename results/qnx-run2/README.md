# qnx-run2: QNX 8.0 guest, tuned host (the headline run)

Dec 12, 2026, 16:44–17:00 UTC, on the dev host (AMD Ryzen 9 3900X, 12 cores, Ubuntu, Linux 7.0).

![servo wake latency with and without the LLM](jitter.png)

*The fraction of 1 kHz servo cycles that woke later than x after their ideal release time (log scale), for 300 s per case. A curve that stays left of the dashed 500 µs line has no late cycles. In B and C the LLM was generating 100% of the time.*

## Setup

- **Target:** QNX 8.0.0 x86_64 (`uname`: `QNX qnx-llm 8.0.0 2026/10/30`), image built with `qnx/make-image.sh` (mkqnximage, `--clusters=llm:0xe`), 4 vCPUs, 4 GB.
- **Host:** `docker/run-qemu.sh` with QEMU 8.2 under KVM. The container runs on host cores 8–11 and uses `-overcommit cpu-pm=on`. `docker/pin-vcpus.sh` pins vCPU1–3 to host cores 8, 9 and 10 and gives vCPU0 (the servo's CPU) host core 11 alone, at nice −20. The host was not otherwise isolated: other services kept running (load average 4.9 before the run, 6.0 after; see `host.txt`).
- **Servo:** `rt_servo`, a two-link arm (IK plus two PID joint servos) at 1 kHz with a 500 µs deadline, `SCHED_FIFO` 80. A runmask pins it to cpu0. Each release is a kernel timer pulse.
- **LLM:** `devllm` (llama.cpp c5023daf6, no patches) serving `/dev/llm` at priority 10. The model is Qwen2.5-0.5B-Instruct q4_k_m with greedy decoding and 128 tokens maximum. `llmcat` clients ran back to back, so the model generated for 100% of B and C.
  - **B:** 3 threads in the `llm` cluster (cpu1–3), via `pthread_cluster_set_and_inherit()`.
  - **C:** 4 threads, no fence, so one llama.cpp thread shares cpu0 with the servo and only priority protects the servo.
- Run with `scripts/qnx-demo.sh /system/bin /system/share/llm/model.gguf 300`. Then `rtstat report`/`rtstat table` produced the report and table, and `tools/plot_jitter.py` drew the chart.

## Results

| case | cycles | late (misses) | of which skipped releases | wake p50 | wake p99 | wake p99.9 | wake max | arm tracking error max |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| A: servo alone | 299,995 | **11** | 5 | 47.6 µs | 52.2 µs | 61.0 µs | 923 µs | 1.05 mm |
| B: + LLM on cpu1–3 | 299,993 | **12** | 7 | 39.3 µs | 51.8 µs | 63.3 µs | 901 µs | 1.32 mm |
| C: + LLM on all 4 CPUs | 299,963 | **42** | 37 | 47.0 µs | 76.3 µs | 90.7 µs | 998 µs | 5.94 mm |

LLM throughput in the guest, from the token logs (time to first token covers the prompt; generation rate runs from the first to the last token):

| case | replies | tokens | generation | time to first token (median / p90) |
|---|---:|---:|---:|---:|
| B: 3 threads, cpu1–3 | 303 | 13,608 | 58.5 tok/s | 223 / 241 ms |
| C: 4 threads, all CPUs | 352 | 15,807 | 65.7 tok/s | 173 / 185 ms |

## What it shows, and what it doesn't

- **B against A: the LLM adds no measurable deadline misses** when QNX fences it off the control CPU: 12 against 11 in 300,000 cycles. The latency distributions overlap all the way down to p99.9.
- **C: priority alone keeps the median and p99 flat.** The p99.9 rises from 61 to 91 µs. C also had 42 late cycles, 37 of them skipped releases. Most of those come from two stalls of about 18 ms and 8 ms, near cycles 143,700 and 144,000. A priority-80 FIFO thread can't be held off for 18 ms by priority-10 work in QNX. Our reading is that the host descheduled vCPU0, but the logs can't prove that, so we count those cycles as misses.
- **The misses in A and B look like host noise.** Each run has a burst of late cycles at the same offset, about 33.8 s in, whether or not the LLM is running. That points to periodic work on the shared Linux host, not anything in the guest.
- **This is a KVM guest on a shared, non-isolated host**, not certified hardware. True zero misses would need host cores dedicated with `isolcpus`/`nohz_full`, or bare metal.

## Host configuration matters (qnx-run1 compared with qnx-run2)

The same test before the host tuning (`../qnx-run1/`), with the 4 vCPUs floating across host cores 8–11 and the default halt behaviour:

| case | qnx-run1 late | qnx-run2 late |
|---|---:|---:|
| A | 426 | 11 |
| B | 4,415 | 12 |
| C | 673 | 42 |

In run1, B was the *worst* case, because cpu0 sat idle between servo cycles. An idle vCPU executes HLT, KVM puts its thread to sleep, and waking it on a busy host took up to 3.9 ms. With `-overcommit cpu-pm=on` the guest's halt stays inside the guest. With one host core per vCPU, QEMU's own threads and the other vCPUs can't preempt the servo's vCPU. 60-second checks along the way:

| host setup (60 s each) | A | B | C |
|---|---:|---:|---:|
| `cpu-pm=on`, vCPUs floating | 75 | 88 | 263 |
| `cpu-pm=on` + one core per vCPU | 0 | 7 | 3 |

## Files

- `*_summary.txt` and `*_servo.log`: rt_servo's own summary for each case
- `*_hist.csv`: wake and response histograms (1 µs bins)
- `*_tokens.csv`: devllm token timeline (`t_ns,job,event,count`)
- `*_devllm.log`: per-job token counts and rates
- `rtstat-report.txt`, `table.md`, `A_alone.svg`, `B_llm_fenced.svg`, `C_llm_unfenced.svg`: rtstat output (timelines with generation windows)
- `jitter.svg` / `jitter.png`: the chart above
- `env.txt` (guest) and `host.txt` (host load and pinning)
- The per-cycle logs (`*_cycles.csv`, about 12 MB each) and the generated answers are kept locally and are not committed. Regenerate them with the command above.
