# /dev/llm: an LLM that can't make a robot arm late

**A 1 kHz real-time control loop keeps its deadline while a large language model generates nonstop on the same QNX 8.0 machine.**

llama.cpp is cross-compiled for QNX 8.0 and served as a QNX resource manager at `/dev/llm`. Next to it, a simulated two-link robot-arm servo runs at 1 kHz with a 500 µs deadline. QNX's scheduler keeps the two apart: kernel timer pulses, `SCHED_FIFO` priorities and a startup-defined CPU cluster that fences llama.cpp's threads off the control core.

![servo wake latency with and without the LLM](results/qnx-run4/jitter.png)

*QNX 8.0 guest (7 vCPUs) under QEMU/KVM, 300 s per case (`results/qnx-run4`). Each curve is the fraction of servo cycles that woke later than x after their ideal release time. In B and C, `/dev/llm` was answering 16 clients at once, nonstop.*

| case (300 s each) | late cycles | wake p50 | wake p99.9 | wake max |
|---|---:|---:|---:|---:|
| A: servo alone | **0** / 300,000 | 42 µs | 61 µs | 402 µs |
| **B: + LLM on cpu1–6 (QNX cluster fence)** | **5** / 299,998 | 40 µs | 84 µs | 790 µs |
| C: + LLM on all 7 CPUs (priority only) | 49 / 299,960 | 51 µs | 96 µs | 858 µs |

- **Next to the servo, the LLM generated 169 tokens/s** in aggregate across 16 concurrent `/dev/llm` clients. That is 3.8× the 45 tok/s of the single-stream setup (`results/qnx-run2`). One stream on its own runs at about 60–68 tok/s, which is the memory-bandwidth limit for a single sequence. The aggregate comes from batching: devllm folds every active reader into one forward pass (`--parallel 16`, continuous batching), so each of 16 concurrent clients gets about 10 tok/s. Model: Qwen2.5-0.5B-Instruct q4_0, llama.cpp unpatched.
- **Fenced, the LLM costs the servo 5 late cycles in 300,000** (0.002%), and the p99.9 wake latency rises from 61 to 84 µs against a 500 µs deadline. Those 5 are scattered single misses. Each lines up in time with the Linux host preempting one of the LLM's vCPUs (`results/qnx-run4/README.md`).
- **C shows why the fence matters.** With one llama.cpp thread on the servo's own CPU, `SCHED_FIFO` priority still holds the median and p99, but late cycles rise to 49, most of them in one 3-second burst.
- These are numbers from a KVM guest on a shared host, not certified hardware. The host configuration matters a lot; see [Host setup](#host-setup-matters).

Full write-up: [`results/qnx-run4/README.md`](results/qnx-run4/README.md). History: the same test single-stream on 4 vCPUs (`qnx-run2`: A 11, B 12, C 42 at 45 tok/s), before host tuning (`qnx-run1`: B 4,415), and 16 streams before the cgroup-weight fix (`qnx-run3`: A 29, B 52).

## How it works

```
QNX 8.0 guest (7 vCPU)
 cpu0                        cpu1-6  (startup cluster "llm" = 0x7e)
 ┌──────────────────────┐    ┌──────────────────────────────────────┐
 │ rt_servo             │    │ devllm  resource manager /dev/llm    │
 │ SCHED_FIFO 80        │    │ priority 10, llama.cpp + ggml-cpu,   │
 │                      │    │ 16 readers batched per forward pass  │
 │ timer_create +       │    │ pthread_cluster_set_and_inherit()    │
 │ SIGEV_PULSE, 1 kHz   │    │ → every worker thread stays off cpu0 │
 │ IK + 2x PID arm      │    └──────────────────────────────────────┘
 └──────────────────────┘          ▲ open/write/read (QNX messages,
                                   │  priority inheritance)
                      shell: echo "…" > /dev/llm; cat /dev/llm   ·   llmcat
```

- **The model is a file.** `devllm` registers `/dev/llm` with `resmgr_attach()` (`src/devllm/frontend_resmgr.c`). One `open()` is one exchange: `write()` the prompt, then `read()` tokens as they are generated. `echo "Is joint 2 tracking?" > /dev/llm; cat /dev/llm` is a complete client.
- **The servo is released by the kernel.** Each 1 ms release is a one-shot absolute `timer_create`/`timer_settime` that delivers a pulse (`SIGEV_PULSE_INIT`, `MsgReceivePulse`) at the servo's priority (`src/platform/platform_qnx.c`). Every cycle is measured against its ideal release time and logged without I/O in the loop. Late cycles feed back into the arm model as tracking error.
- **QNX-specific isolation:**
  - `SCHED_FIFO` 80 for the servo, priority 10 for the model.
  - `ThreadCtl(_NTO_TCTL_RUNMASK)` pins the servo to cpu0.
  - QNX 8.0 **scheduling clusters**: a runmask must equal a cluster, so the image defines `llm:0x7e` (CPUs 1–6) with `startup-x86 -c` (via the `--clusters` mkqnximage option in `qnx/opt_scripts/opt_clusters`). `devllm` joins it with `pthread_cluster_set_and_inherit()`, and every llama.cpp worker thread inherits it without llama.cpp being modified.
  - Message passing gives the resource manager priority inheritance.

More detail: `docs/ARCHITECTURE.md`.

## Build and run (QNX 8.0, x86_64 QEMU)

Requirements:
- QNX SDP 8.0 (free QNX Everywhere license) installed at `~/qnx800`. The toolchain is `qcc`/`q++` with `gcc_ntox86_64` 12.2.0.
- A Linux x86_64 host with `/dev/kvm`, Docker, CMake ≥ 3.16 and git.
- A small GGUF model: `qwen2.5-0.5b-instruct-q4_0.gguf` (about 430 MB) from https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF. On x86, q4_0 is faster than q4_k_m because llama.cpp repacks it for AVX2.
- At least 8 host cores you can give the VM. The defaults are for a 12-core Ryzen 9 3900X: the LLM vCPUs go on host cores 3–8, and the servo's vCPU sits alone on core 11, in its own L3 complex. Set `QNX_CPUSET`/`QNX_RT_CORE` for other CPUs (see `docker/run-qemu.sh`).

```sh
source ~/qnx800/qnxsdp-env.sh

# 1. cross-compile llama.cpp + our code for QNX 8.0 x86_64
#    (clones https://github.com/ggml-org/llama.cpp at c5023daf6 into third_party/, no patches)
qnx/build-qnx.sh ~/qnx800                     # -> qnx/stage/bin/{devllm,llmcat,rt_servo,test_core}

# 2. build a bootable QNX 8.0 image with the binaries, the model and the llm:0x7e cluster
qnx/make-image.sh path/to/qwen2.5-0.5b-instruct-q4_0.gguf ~/qnx800 ~/hackathons/qnx/image

# 3. boot it under KVM in Docker: 7 vCPUs, 6 GB, host cores 3-8 + 11, cpu-pm=on,
#    one host core per vCPU, container cpu-shares at the maximum
HEADLESS=1 docker/run-qemu.sh ~/hackathons/qnx/image/output
ssh -p 2222 root@127.0.0.1                    # guest sshd, key from make-image.sh
```

In the guest (`devllm` starts at boot from `qnx/snippets/post_start.custom`):

```sh
qnx# /system/bin/test_core                                   # unit tests: "all tests passed"
qnx# echo "Is joint 2 tracking?" > /dev/llm ; cat /dev/llm
qnx# /system/bin/llmcat -t "List three checks before enabling a robot arm."
qnx# /system/bin/rt_servo --cpu 0 --prio 80 --duration-s 30     # live status line
qnx# sh /data/home/root/qnx-demo.sh /system/bin /system/share/llm/model.gguf 300   # A/B/C as in qnx-run4; copy scripts/qnx-demo.sh in first
```

Analyse on the host:

```sh
scp -P 2222 'root@127.0.0.1:/dev/shmem/qnx-run/*' results/my-run/
python3 tools/tokrate.py results/my-run/*_tokens.csv          # aggregate tok/s, time to first token
(cd tools/rtstat && cargo build --release)
tools/rtstat/target/release/rtstat table results/my-run/*_cycles.csv
uv run tools/plot_jitter.py results/my-run/jitter.svg "title" A=results/my-run/A_alone_cycles.csv B=results/my-run/B_llm_fenced_cycles.csv
```

Step-by-step detail: `docs/INSTALL.md` and `docs/RUNNING.md`.

## Host setup matters

A vCPU is an ordinary Linux thread, and whenever the host deschedules it the guest sees a late timer, whatever OS it runs. The same QNX test with the vCPUs floating on host cores 8–11 (`results/qnx-run1`) had 426, 4,415 and 673 late cycles in A, B and C. `docker/run-qemu.sh` now applies three settings, none of which needs root:

- **`-overcommit cpu-pm=on`**: an idle vCPU halts inside the guest instead of exiting to KVM. Waking a halted vCPU on a busy host cost up to 3.9 ms. That made B, where cpu0 idles between cycles, the worst case.
- **One host core per vCPU** (`docker/pin-vcpus.sh`): the servo's vCPU gets a host core alone, at nice −20, in an L3 complex the LLM doesn't use.
- **`--cpu-shares` at its maximum.** Docker's default cgroup weight is shared by all of the container's threads, so on each host core one vCPU counted for about 1/7 of any other container's thread. Busy host services then kept the LLM's vCPUs waiting for up to 137 ms. A guest vCPU that is descheduled can hold up the servo's CPU too, for example through a kernel lock or an IPI. Raising the weight took B from 52 to 5 late cycles (`results/qnx-run3` against `qnx-run4`).

The few late cycles that remain still line up with host preemption. Removing those needs root (fencing host services off the VM's cores, or `isolcpus`/`nohz_full`). That is written up, but not applied, in `docs/HOST_ISOLATION.md`.

`cpu-pm=on` keeps every vCPU thread at 100% of its host core, so give the VM cores you don't need for anything else.

## Repository layout

```
src/platform/   platform.h + platform_qnx.c (QNX) / platform_posix.c (Linux stand-in)
src/servo/      rt_servo (1 kHz arm servo), arm model, latency stats
src/devllm/     /dev/llm core, QNX resource manager front end, Linux socket front end
src/llm/        llama.cpp generator (public llama.h API only)
src/tools/      llmcat client
tests/          test_core (protocol, stats, arm); passes on QNX 8.0 and Linux
tools/rtstat/   Rust host tool: deadline report, table, SVG timelines
tools/plot_jitter.py   headline latency chart
cmake/ qnx/     QNX toolchain file, cross-build, mkqnximage snippets + --clusters option
docker/         QEMU/KVM runner image, run-qemu.sh, pin-vcpus.sh
scripts/        qnx-demo.sh (A/B/C in the guest), linux-demo.sh (Linux stand-in)
results/        qnx-run4 (headline), qnx-run3 (before the weight fix), qnx-run2 (single stream), qnx-run1 (untuned host), qnx-run0, linux-run2 (stand-in)
```

llama.cpp is **not vendored and this is not a fork**. `qnx/build-qnx.sh` clones upstream https://github.com/ggml-org/llama.cpp at a pinned commit, and any QNX patches would live in `qnx/patches/` (none are needed).

## Linux stand-in

The same core code builds natively on Linux with a POSIX platform layer and a unix-socket front end. That made development possible before the SDP was installed. Its numbers in `results/linux-run2` were taken unprivileged, with `SCHED_OTHER` (546, 1,685 and 2,190 misses in 60 s). They show why an unprivileged general-purpose scheduler isn't enough. They are not QNX numbers, and they say nothing about Linux with `SCHED_FIFO`/PREEMPT_RT.

```sh
cmake -B build -S . -DCT_LLAMA_DIR=/path/to/llama.cpp && cmake --build build -j8
./build/test_core && scripts/linux-demo.sh build model.gguf 60
```

## How it was built

Built from scratch for the QNX Global Hackathon (submission period Nov 2 – Dec 15, 2026). The timeline:
- **Dec 10:** design, portable core, Linux stand-in and measurement method.
- **Dec 11–12:** QNX SDP 8.0 installed.
- **Dec 12:** first cross-build, the QNX resource manager and timer pulses working on target, the QNX 8.0 cluster fix, the host tuning, and the measurement campaign. Then continuous batching (45 → 169 tok/s) and the cgroup-weight fix that kept the servo on time at that load.

`PLAN.md`, `JUDGING.md`, `SUBMISSION.md` and `SUBMISSION_ENTRY.md` are the working documents for the entry.

## License

MIT (`LICENSE`). llama.cpp, fetched at build time, is MIT-licensed by its authors.
