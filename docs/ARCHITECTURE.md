# Architecture

`/dev/llm` puts a llama.cpp language model and a hard real-time servo loop on the same QNX 8.0 machine and shows
that the model cannot make the loop late. This document covers the components, the `/dev/llm` protocol, the
scheduling and CPU-affinity design, and how data flows from the loop to the plots.

Diagram (also used on the site and in the video): `site/charts/architecture.svg`.

## Components

| Component | Files | Language | Role |
|---|---|---|---|
| Platform layer | `src/platform/platform.h`, `platform_qnx.c`, `platform_posix.c` | C11 | The only OS-specific code: clock, real-time thread setup, CPU fencing, periodic release source |
| `/dev/llm` core | `src/devllm/devllm.c`, `devllm.h` | C11 | Job queue, sessions, one generator thread, blocking readers, token log |
| Front ends | `src/devllm/frontend_resmgr.c` (QNX), `frontend_sock.c` (Linux) | C11 | Expose the core as a path: resource manager on QNX, unix socket on Linux |
| LLM backend | `src/llm/llm_llama.cpp`, `llm_llama.h` | C++17 | llama.cpp through the public `llama.h` API only: chat template, tokenize, decode, sample, stream pieces |
| `devllm` | `src/devllm/devllm_main.c` | C11 | The server: options, CPU fence, backend choice (`--model` or `--fake`), front end |
| `rt_servo` | `src/servo/rt_servo.c`, `arm.c`, `rtstats.c` | C11 | 1 kHz two-link arm servo with per-cycle deadline accounting |
| `llmcat` | `src/tools/llmcat.c` | C11 | Client for either front end |
| `test_core` | `tests/test_core.c` | C11 | Protocol (with the fake backend), statistics and arm-model tests |
| `rtstat` | `tools/rtstat/` | Rust, no deps | Host analyzer: report, table, SVG timeline |
| Build/boot | `CMakeLists.txt`, `cmake/qnx-x86_64.toolchain.cmake`, `qnx/build-qnx.sh`, `qnx/make-image.sh`, `qnx/snippets/*.custom`, `docker/` | CMake, sh | Cross-build with the SDP, image with `mkqnximage`, boot under QEMU/KVM |

Language choice: C for everything that runs on the target (the resmgr and dispatch APIs are C; the real-time loop must
not allocate or hide a runtime), C++ only where llama.cpp requires it, Rust for host tooling where it costs nothing.
Rust on QNX 8 is a tier-3 target and was kept off the critical path.

## The `/dev/llm` protocol

The same semantics on both front ends (`src/devllm/devllm.h`):

1. **One `open()` is one exchange.** Each open file descriptor gets its own session (on QNX, a custom OCB).
2. **`write()` appends to the prompt.** Any number of writes.
3. **The first `read()` submits the prompt.** Further reads block until the generator produces more text and return it
   as it arrives (streaming). A read returns **0 (EOF)** when generation ends.
4. **Write-only open:** if the client closes without reading, the prompt is submitted on `close()` and becomes the
   *latest* job.
5. **Read-only open:** a client that reads without writing attaches to the latest job and streams it from the
   beginning. Together, 4 and 5 make the shell idiom work:
   ```sh
   echo "Is joint 2 tracking?" > /dev/llm ; cat /dev/llm
   ```
6. **One generator, many readers.** A llama context is not thread-safe, so one generator thread runs jobs in FIFO order.
   Any number of readers can block at once; each reads its own job at its own offset.
7. **Non-blocking reads** return `EAGAIN` while no new text is ready.

The Linux front end can't create a character device without root (no CUSE), so it uses a unix socket with the same
semantics; `shutdown(SHUT_WR)` plays the role of "first read". `llmcat` detects which one it is talking to: socket →
connect + half-close; anything else → `open(O_RDWR)`, `write`, `read` until EOF.

### On QNX: the resource manager

`src/devllm/frontend_resmgr.c` (built and run on QNX 8.0, Dec 12, 2026):

- `resmgr_attach(dpp, &rattr, "/dev/llm", _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &g_attr)` registers the path,
  `S_IFCHR | 0666`, in the process manager's path space.
- `iofunc_funcs_t` with `llm_ocb_calloc` / `llm_ocb_free` gives every open a `struct llm_ocb` that embeds the
  standard `iofunc_ocb_t` plus a `devllm_session`.
- `io_write`: `iofunc_write_verify`, then `resmgr_msgget` pulls the payload into the session's prompt.
- `io_read`: `iofunc_read_verify`; drops the attribute lock while blocked in `devllm_session_read` so other clients are
  not serialised behind a slow reader; replies with `MsgReply` and returns `_RESMGR_NOREPLY`.
- A dispatch **thread pool** (`lo_water 2`, `hi_water 8`, `maximum 32`) serves concurrent clients. Each blocked reader
  holds one pool thread.
- **Priority inheritance:** QNX message passing runs the server thread that receives a message at the sending client's
  priority, so a high-priority client is not stuck behind low-priority work in the server.

Every `open`, `write` and `read` on `/dev/llm` is a QNX message (`MsgSend` under the libc call) to `devllm`. Clients
need no SDK: a shell, C, or any language that can open a file works.

Stretch goals not done: deferred replies from the generator thread instead of a blocked pool thread per reader,
`io_notify` for `select()`/`ionotify()`, adaptive-partitioning budgets for the LLM.

## Scheduling and CPU affinity

The guest has 7 vCPUs (4 in the earlier single-stream runs). Design target:

| Thread | CPU | Policy / priority | How |
|---|---|---|---|
| `rt_servo` control thread | cpu0 only | `SCHED_FIFO` 80 | `plat_make_thread_rt(80, 0, ...)`: `pthread_setschedparam` + `ThreadCtl(_NTO_TCTL_RUNMASK, 1<<0)` |
| servo release | n/a | pulse at the servo's priority | `ChannelCreate` + `ConnectAttach`, `SIGEV_PULSE_INIT(&ev, coid, prio, code, 0)`, `timer_create(CLOCK_MONOTONIC, &ev, ...)`, `timer_settime` periodic, `MsgReceivePulse` in the loop |
| servo monitor (status line) | any | low | plain thread, prints once a second from atomics |
| `devllm` main, pool, generator, ggml workers | cpu1–6 | 10 (`on -p 10`) | `plat_restrict_cpus_inherit(mask)`: `pthread_cluster_set_and_inherit("llm", "llm")` before any thread is created, so every llama.cpp worker inherits the `llm` cluster (cpu1–6, defined at boot with `startup -c llm:0x7e`; QNX 8.0 rejects a runmask that matches no cluster) |

Why it holds, in three independent mechanisms:

1. **The release comes from the kernel.** The servo blocks in `MsgReceivePulse`; the timer pulse is delivered at the
   servo's priority, so the thread becomes ready at release time without polling.
2. **Priority-preemptive scheduling.** At FIFO 80, the servo preempts the model's threads (priority 10) the moment it is
   ready, on any CPU it is allowed to run on.
3. **The runmask.** ggml's worker threads never run on cpu0, so the servo doesn't even share a core or its cache with them.

Case C turns off (3) on purpose (`devllm --avoid-cpu -1`) to show that (1) and (2) are enough on their own.

Process setup (`plat_rt_process_init`): `mlockall(MCL_CURRENT | MCL_FUTURE)` so no page faults hit the loop, and
optionally `ClockPeriod` (`rt_servo --tick-us`) to shorten the system tick.

On Linux the same API maps to `clock_nanosleep(TIMER_ABSTIME)`, `sched_setaffinity`, `SCHED_FIFO` if permitted (otherwise
`SCHED_OTHER`, reported in every log line), and timer slack set to 1 ns.

### What QEMU/KVM adds

Each vCPU is an ordinary host thread. If the host deschedules it, the guest sees a late wake-up that QNX cannot
prevent. So case A (servo alone) measures the platform floor, and the claim is about the model's *added* effect:
B − A and C − A. The video and write-up say plainly that the numbers come from a KVM guest on a shared host.

## The servo loop

Per cycle (`src/servo/rt_servo.c`, `arm.c`):

1. Wait for the release (`plat_timer_wait`), which returns the **ideal** release time `first + k × period` and how many
   releases were skipped.
2. Record the start time. Move the end-effector target along a circle, solve two-link inverse kinematics for the joint
   setpoints, run two PID position servos, integrate the joint model. All doubles, no allocation, bounded time.
   `--spin-us` adds extra work to model a heavier controller.
3. Record the finish time. Wake latency = start − release; response = finish − release; miss = response > deadline
   (default 500 µs). Skipped releases count as misses.
4. Store the sample in a **preallocated buffer** and update a fixed 1 µs-bin histogram (0–1999 µs plus overflow). No I/O.

Late cycles feed into the plant model, so a deadline miss shows up as arm tracking error, not just as a counter.
The CSV (`--log`) and histogram (`--hist`) are written only after the run.

## Data flow

```
rt_servo ──(after run)──> cycles.csv   cycle,release_ns,wake_ns,resp_ns,skipped,miss,track_err_um
         └─────────────> hist.csv      1 µs bins
         └─(stderr, 1 Hz)> status line
devllm   ──(line-buffered)> tokens.csv  t_ns,job,event(queued|start|token|end),count
                                │   same CLOCK_MONOTONIC as the servo
                                ▼
           scp to host ──> rtstat report --cycles … --tokens … --svg …
                           rtstat table *_cycles.csv
                                ▼
           report: misses, skipped, wake p50/p99/p99.9/max, response max, tracking error,
                   split into "LLM generating" and "LLM idle" windows
           SVG:    min–max and median wake latency per pixel column (log scale), deadline line,
                   miss ticks along the top, shaded generation windows
```

## Build structure

`CMakeLists.txt` picks the platform and front end from `CMAKE_SYSTEM_NAME`:

- QNX: `platform_qnx.c`, `frontend_resmgr.c`, `_QNX_SOURCE`, libs `m` and `socket` (pthreads and resmgr are in libc).
- Linux: `platform_posix.c`, `frontend_sock.c`, `Threads::Threads`, `m`.

llama.cpp is added with `add_subdirectory` when `-DCT_LLAMA_DIR` is set, with `GGML_NATIVE=OFF` (the guest CPU is not
the build CPU), `GGML_OPENMP=OFF` (one pthreads code path on both targets), and static libraries. Without it, `devllm`
supports only `--fake`.
