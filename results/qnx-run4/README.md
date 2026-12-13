# qnx-run4: 16 streams with the container's CPU weight raised

Dec 12, 2026, ~21:40 UTC, on the dev host (Ryzen 9 3900X). The setup is the same as [`qnx-run3`](../qnx-run3/README.md), with one host change: `docker update --cpu-shares 262144 qnx-qemu`, which sets cgroup v2 `cpu.weight` 10000 instead of 100. `docker/run-qemu.sh` now sets this at start (`QNX_CPU_SHARES`). No root was needed.

![servo wake latency, 16 LLM streams, weight fix](jitter.png)

| case (300 s each) | late | skipped | wake p50 | wake p99 | wake p99.9 | wake max | arm error max |
|---|---:|---:|---:|---:|---:|---:|---:|
| A: servo alone | **0** / 300,000 | 0 | 41.8 µs | 49 µs | 61.2 µs | 402 µs | 0.92 mm |
| B: + 16 streams, LLM fenced to cpu1–6 | **5** / 299,998 | 2 | 39.8 µs | 72 µs | 84.1 µs | 790 µs | 0.93 mm |
| C: + 16 streams, LLM on all 7 CPUs | **49** / 299,960 | 40 | 50.8 µs | 83 µs | 95.9 µs | 858 µs | 1.47 mm |

Throughput (`tools/tokrate.py`): B 169.1 tok/s aggregate (977 replies, TTFT median 276 ms), C 228.1 tok/s. The single-stream baseline in qnx-run2 was 45.0.

## What fixed it

The late cycles in run3 were not compute overruns. The servo's compute time never went above 46 µs. In every miss, the servo's vCPU ran nothing for 0.5–6 ms, so whole 1 ms releases were skipped. A host-side sampler (it read each vCPU thread's `/proc/<tid>/schedstat` run-queue wait every 0.5 ms, pinned to cores 0–2) showed:

- The servo's own vCPU (alone on host core 11, nice −20) was almost never kept waiting.
- The **other** vCPUs were often kept waiting by the host, for up to 137 ms at a time, and the servo's misses lined up with those waits within ±10 ms. A QNX vCPU descheduled by the host while the guest needs it (a held kernel lock, an IPI) holds up cpu0 too.
- The reason they were kept waiting: Docker's default cgroup weight (100) is shared by all of the container's threads. On each host core a vCPU therefore counted for about 100/7 against a single thread of any other container. Busy host services (alloy, dockerd, postgres) then won the core.

Measured along the way (B, 16 streams):

| host setting | late cycles |
|---|---:|
| weight 100 (run3) | 52 / 300 s; 30 / 120 s |
| weight 100, LLM vCPUs at nice −19 | 180 / 120 s (worse: it starves the host's per-core kernel threads; reverted) |
| **weight 10000** | 0, 1, 5 / 120 s; **5 / 300 s (this run)** |

## What's left

C still has 49 late cycles, mostly one burst between 137 s and 140 s, which is host-side. B has 5 scattered ones. The rest still line up with host preemption of LLM vCPUs: host services and kernel threads keep running on the VM's cores. Removing that needs root (CPU fencing of host services, or `isolcpus`/`nohz_full`), which is drafted but not applied in [`docs/HOST_ISOLATION.md`](../../docs/HOST_ISOLATION.md).

## Reproduced from a clean checkout

On the same evening I cloned `main` into an empty directory, ran `qnx/build-qnx.sh`, ran `qnx/make-image.sh` with `qwen2.5-0.5b-instruct-q4_0.gguf` into a fresh image directory, booted it with plain `HEADLESS=1 docker/run-qemu.sh <image>/output` (all defaults), and ran `sh qnx-demo.sh /system/bin /system/share/llm/model.gguf 60`. `test_core` passed in the guest. Over 60 s per case: 0, 0 and 0 late cycles in A, B and C (p99.9 79, 94 and 88 µs), and B at 170.0 tok/s aggregate. That run is not committed, because 60 s per case is too short to quote as a result.
