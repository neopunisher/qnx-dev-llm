# PLAN: llama.cpp on QNX 8.0 as `/dev/llm`, next to a hard real-time servo

Deadline: **Tue Dec 15, 2026, 1:00 PM Central** (the official rules say 2:00 PM Eastern, which is the same moment).
Written Thu Dec 10. That leaves five working days, and day 1 is blocked on getting the QNX SDP (see "Blocking steps").

## 1. What the demo proves

1. **llama.cpp runs natively on QNX 8.0** (x86_64, CPU inference, QEMU/KVM guest on the dev host).
2. **The model is a QNX resource manager.** `devllm` registers `/dev/llm` with `resmgr_attach()`. Any process, in any language, including a shell, can use it:
   ```sh
   echo "Is joint 2 tracking?" > /dev/llm ; cat /dev/llm     # shell
   llmcat "Summarise the last fault"                         # C client: open/write/read
   ```
3. **A 1 kHz robot-arm joint servo never misses its 500 µs deadline while the model is generating.** `rt_servo` runs a two-link arm (IK plus two PID joint position servos) at `SCHED_FIFO` priority on its own core. It logs every cycle's wake latency and response time against the ideal release time. The proof is a histogram, a max-latency figure and a miss count, compared across three cases: LLM idle, LLM busy on other cores, and LLM busy on *all* cores (where priority alone has to protect the loop).

## 2. Architecture

```mermaid
flowchart LR
  subgraph HOST["the dev host (Ubuntu, Ryzen 3900X, /dev/kvm)"]
    DOCKER["docker: ubuntu:24.04 + qemu-system-x86<br/>docker/run-qemu.sh"]
    RTSTAT["rtstat (Rust)<br/>CSV to report and SVG"]
  end
  subgraph QNX["QNX 8.0 guest (KVM, 4 vCPU, 4 GB)"]
    direction TB
    subgraph CPU0["cpu0: reserved"]
      SERVO["rt_servo<br/>SCHED_FIFO 80<br/>timer_create + pulse<br/>arm IK + 2x PID @1 kHz"]
    end
    subgraph CPU13["cpu1-3: runmask"]
      DEVLLM["devllm resource manager<br/>/dev/llm<br/>iofunc + thread pool"]
      GEN["generator thread (prio 10)<br/>llama.cpp + ggml-cpu<br/>3 worker threads"]
    end
    CLIENTS["shell: echo / cat<br/>llmcat"]
    LOGS[("/data: cycles.csv,<br/>tokens.csv")]
  end
  DOCKER -- boots --> QNX
  CLIENTS -- "open/write/read<br/>(QNX messages)" --> DEVLLM
  DEVLLM --> GEN
  SERVO --> LOGS
  GEN --> LOGS
  LOGS -- scp --> RTSTAT
```

How the code is split up, so that most of it can be built and tested before the SDP arrives:

| Layer | Files | QNX | Linux (today) |
|---|---|---|---|
| Platform | `src/platform/platform.h` | `platform_qnx.c`: `ClockPeriod`, `timer_create` + `SIGEV_PULSE` + `MsgReceivePulse`, `ThreadCtl(_NTO_TCTL_RUNMASK)` + `pthread_cluster_set_and_inherit()` (QNX 8.0 clusters), `SCHED_FIFO` | `platform_posix.c`: `clock_nanosleep(TIMER_ABSTIME)`, `sched_setaffinity`, `SCHED_FIFO` if permitted (otherwise `SCHED_OTHER`, reported as such), timer slack set to 1 ns |
| Device front end | `src/devllm/frontend.h` | `frontend_resmgr.c`: `resmgr_attach("/dev/llm")`, custom OCB per open, `io_read`/`io_write`, dispatch thread pool | `frontend_sock.c`: unix socket with the same protocol (`shutdown(SHUT_WR)` = "prompt finished"); there is no CUSE without root |
| Core (portable C11) | `src/devllm/devllm.c`, `src/servo/arm.c`, `src/servo/rtstats.c` | same | same |
| LLM | `src/llm/llm_llama.cpp` (public `llama.h` API only) | same | same |
| Programs | `rt_servo`, `devllm`, `llmcat`, `test_core` | same | same |
| Host tooling | `tools/rtstat` (Rust, no deps) | n/a (runs on Mac/Linux) | builds and tests on Mac |
| Build/boot | `cmake/qnx-x86_64.toolchain.cmake`, `qnx/build-qnx.sh`, `qnx/make-image.sh`, `qnx/snippets/*.custom`, `docker/run-qemu.sh` | built and run on QNX 8.0 (Dec 12) | `docker/run-qemu.sh` KVM path checked (boots to SeaBIOS) |

**`/dev/llm` protocol** (the same on both front ends): one `open()` is one exchange. `write()` adds to the prompt. The first `read()` submits it, and further reads stream tokens as they are generated, returning 0 at the end. A write-only open submits its prompt on `close()`, and that prompt becomes the "latest" job. A read-only open streams the latest job from the beginning, which is what makes `echo > /dev/llm; cat /dev/llm` work. One generator thread runs jobs in FIFO order (a llama context isn't thread-safe), while any number of readers can block. On QNX the attribute lock is released while a reader blocks, and message passing gives priority inheritance, so a pool thread serving a high-priority client runs at that client's priority.

**Why this split works on QNX.** The servo doesn't get its timing from a cooperative scheduler. It gets it from (a) a kernel timer pulse delivered at the servo's priority, (b) `SCHED_FIFO` 80 against the LLM's priority 10, and (c) a runmask that fences ggml's worker threads off cpu0. Case C in the measurement plan turns (c) off on purpose, to show that (a) and (b) are enough by themselves.

### Language choice

- **C** for everything that runs on QNX: the resmgr (`iofunc`/`dispatch` are C APIs, and every QNX resmgr example is C), the RT loop (no allocation and no hidden runtime in the hot path), and the glue to llama.cpp's C API.
- **C++** only in `llm_llama.cpp`, because llama.cpp is C++ and ships with the SDP's `q++`.
- **Rust** for host tooling: `tools/rtstat` (log analyzer and SVG plotter). Rust on QNX 8 is a tier-3 target that needs nightly `build-std` plus the SDP's linker. That is a fine stretch goal, but it would put toolchain risk on the critical path with five days left. On the host, Rust costs nothing and has no dependencies (`cargo build` works offline).

## 3. Milestones (dated, Central time)

| # | When | Milestone | Done when |
|---|---|---|---|
| M0 | Thu Dec 10 (done) | Linux stand-in, measurement method, docs, QNX build/boot files written | `test_core` passes; `scripts/linux-demo.sh` produces A/B/C results; `rtstat` renders SVGs (see `results/README.md`) |
| **B1** | **Thu Dec 10, by end of day (hard limit Fri Dec 11, 10:00 AM)** | **Carter: myQNX account, QNX Everywhere license, QNX Software Center, SDP 8.0 and the QEMU quick-start package installed on the dev host** | `source ~/qnx800/qnxsdp-env.sh && qcc -V` works |
| M1 | Fri Dec 11, AM | QNX 8.0 boots under KVM on the dev host (QSTI QEMU image first, `mkqnximage` second) via `docker/run-qemu.sh`; ssh into the guest | `uname -a` on QNX over ssh |
| M2 | Fri Dec 11, PM | Our C code cross-compiles; `platform_qnx.c` fixed up; `test_core` and `rt_servo` run on QNX | servo alone in the guest: miss count and max latency recorded |
| M3 | Sat Dec 12 | llama.cpp cross-compiles for QNX (patches in `qnx/patches/`); `devllm` serves `/dev/llm` via resmgr; `llmcat` and `echo`/`cat` work | answer from qwen2.5-0.5b read from `/dev/llm` on QNX |
| M4 | Sun Dec 13 | Measurement campaign in the guest: A (servo alone), B (LLM fenced), C (LLM on all cores, priority only), 5+ min each; `rtstat` reports and SVGs | table plus plots committed under `results/qnx-*` |
| **D** | **Sun Dec 13, 6 PM** | **Go/no-go on scope** (see fallbacks) | |
| M5 | Mon Dec 14 | README for judges (build/run instructions: QNX 8.0, QEMU x86_64, qcc/gcc_ntox86_64), new public GitHub repo under neopunisher with MIT license, video recorded and edited (< 3 min), uploaded to YouTube as public | all submission fields drafted on Devpost |
| M6 | **Tue Dec 15, by 10:00 AM** | Submit (three hours of buffer before 1 PM CT) | Devpost shows "submitted" |

Stretch goals, only if M4 is done by Sunday noon: deferred-reply `io_read` (`_RESMGR_NOREPLY` + `MsgReply` from the generator) instead of a blocked pool thread per reader; `io_notify` so `select()`/`ionotify()` work on `/dev/llm`; a QNX-native port of `rtstat`; aps (adaptive partitioning) budgets for the LLM partition.

## 4. Risks and mitigations

| # | Risk | Likelihood / impact | Mitigation |
|---|---|---|---|
| R1 | **SDP access is delayed.** The license can take up to an hour to show up, the installer may not support the host's Ubuntu release (kernel 7.0; the QSTI QEMU docs list Ubuntu 22.04/24.04 hosts), or the download is large. | Medium / fatal: the rules need it "genuinely builds for or runs on QNX 8.0" and the video must show it running on the target | Do it today. If the host OS is rejected, install the SDP inside an `ubuntu:24.04` container on the dev host with `~/qnx800` bind-mounted. Ask on the QNX Discord (official support channel) early. |
| R2 | **llama.cpp fails to build on QNX** (missing libc functions, `<sys/prctl.h>`, `std::filesystem` or threading differences). | Medium / high | Upstream ggml already guards Linux-only code with `__gnu_linux__`. Prior art: `github.com/qnx-ports` has a `llama.cpp` fork with a `qnx-8.0` branch (seen Dec 10, last pushed Aug 2026). Check its diff and the QNX ports dashboard before patching anything ourselves. Keep patches small, in `qnx/patches/`. Fallback: ship the demo with `devllm --fake` plus CPU-burner threads only if M3 slips past Sunday, and say so plainly. |
| R3 | **QNX API details in the untested files** (`resmgr_msgget` offset semantics, `iofunc_*_verify` prototypes with a custom OCB, `SIGEV_PULSE_INIT` priority, `getopt_long` availability). | High / low | They're small and isolated in `platform_qnx.c` and `frontend_resmgr.c`. Fix them against the SDP headers on M2/M3. A deferred-reply variant is a stretch goal, not a dependency. |
| R4 | **The virtualization layer causes latency.** The dev host is a shared host and the QEMU vCPU threads are normal Linux threads. The Linux runs (see `results/`) show multi-millisecond host stalls even at idle. A stalled vCPU looks like a deadline miss inside QNX, and QNX can't prevent it. | High / high for the headline claim | (1) Pin the container to dedicated host cores (`docker run --cpuset-cpus`) and keep other load off them during runs. (2) Measure the servo alone (case A) first. Any misses there come from the host, and the claim becomes "the LLM adds zero misses" (B and C compared with A), which is still the point. (3) If Carter agrees, run the vCPU threads `SCHED_FIFO` on the host: needs a docker `--cap-add SYS_NICE` or an rtprio limit change, which is Carter's call on his own host. (4) Report honestly in the video: guest numbers on a shared KVM host, not bare metal. (5) If Carter has a Raspberry Pi 5, QNX publishes a Pi 5 quick-start image; the same code would run on real hardware. |
| R5 | **Guest is too slow for a pleasant demo.** | Low / medium | Use qwen2.5-0.5b-instruct q4_k_m (470 MB): on the host it generated ~44 tok/s with 8 threads. Expect a fraction of that on 3 vCPUs, which is still readable on video. |
| R6 | **Model file does not fit the image's system partition.** | Medium / low | Copy it to `/data` over ssh after boot instead of baking it in (`scp -P 2222`). |
| R7 | **Video shows Linux, not QNX.** | Must not happen | Every on-screen run in the video comes from the QNX guest (`uname -a` on screen). Linux numbers only appear, labelled, as the "how we measure" slide. |
| R8 | Scope creep | Medium | Fixed order: boot, servo, llama, resmgr, measure, video. Stretch goals only after M4. |

## 5. Measurement method (proved on Linux today)

- Release times are ideal (`first + k * period`), not "when we woke up", so drift and overruns can't hide.
- Per cycle: wake latency = start - release; response = finish - release; miss = response > 500 µs; skipped releases count as misses.
- No I/O in the loop: samples go into a preallocated buffer, and a low-priority monitor thread prints once a second.
- `devllm --token-log` records generation start/end and every token with the same monotonic clock. `rtstat` splits the servo's cycles into "LLM generating" and "LLM idle" windows.
- Three scenarios, each run for the same duration: **A** servo alone, **B** LLM fenced to other cores, **C** LLM on all cores.
- The Linux numbers are from `SCHED_OTHER` (unprivileged user, so `SCHED_FIFO` was refused). They show why an unprivileged general-purpose scheduler is not enough. They are **not** QNX numbers.

## 6. Blocking steps for Carter (cannot be automated here)

1. **Today, Dec 10:** create or log in to a myQNX account, request the free **QNX Everywhere** non-commercial license (https://qnx.software/en/developers/get-started/qnx-everywhere), accept it in License Manager, and install **QNX Software Center**, then **QNX SDP 8.0** and the **`com.qnx.qnx800.quickstart.qemu`** package on the dev host (default `~/qnx800`). Allow up to an hour for the license to appear.
2. **Today, Dec 10:** join the hackathon on Devpost (qnx.devpost.com) if not already registered (Carter's account; not done by Claude).
3. **By Mon Dec 14:** create the public GitHub repo under neopunisher (new repo, MIT license visible in About), push, record the video, upload it to YouTube as public.
4. **By Tue Dec 15, 10:00 AM CT:** submit on Devpost (category: Robotics & Medical; see `SUBMISSION.md`).

## Plan B

**Switch points:** if the /dev/llm server slips, drop it and the codelab and ship a plain llama.cpp port run from the command line, which still qualifies. If the QNX license or SDP isn't installed by **Sat Dec 12**, skip QNX, since every version needs it.
