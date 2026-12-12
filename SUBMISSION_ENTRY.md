# Devpost entry text: /dev/llm

Paste-ready text for the Devpost form. Numbers come from the **QNX 8.0** run in `results/qnx-run4/` (Dec 12, 2026).
Linux numbers appear only where they are labelled as Linux. Only `[[REPO NAME]]` and `[[YOUTUBE URL]]` are left to fill.

---

## Project name

/dev/llm: an LLM that can't make a robot arm late

## Tagline (≤ 200 characters)

A 1 kHz robot-arm servo keeps its 500 µs deadline while llama.cpp serves 16 clients at 169 tok/s beside it, as /dev/llm, a QNX 8.0 resource manager.

(150 characters.)

## Category and bonus

- **Category:** Robotics & Medical ("real-time applications where timing, safety, or reliability is critical").
- **Bonus prize considered:** Best Use of QNX-specific Technologies (resource manager, message passing with priority
  inheritance, kernel timer pulses, runmasks and QNX 8.0 scheduling clusters defined at startup, `mkqnximage` boot snippets and a custom mkqnximage option). Judged across all categories; nothing extra to select unless the form asks.
- Not entering Open-Source Contribution & Ports (see `JUDGING.md` for why).

## Inspiration

Robot and medical-device makers want a language model on the machine itself: an operator asks "why did joint 2 fault?",
gets a summary of the last run, or gives a spoken command, without a cloud round trip and without a second computer.
The catch is the control loop. A joint servo running at a kilohertz has a contract with physics: an answer that comes
late is tracking error, and tracking error is a scrapped part or a safety stop. An LLM is the opposite of a polite
neighbour; it wants every core and every cache line.

The usual answer is to give the model its own SoC or hypervisor partition. We wanted to see whether a real-time
operating system makes that unnecessary, and to prove it with numbers rather than say it.

## What it does

- **Puts the model in the filesystem.** `devllm` is a QNX resource manager that registers `/dev/llm`. One `open()` is
  one exchange: write a prompt, read tokens back as they are generated. It works from the shell
  (`echo "Is joint 2 tracking?" > /dev/llm ; cat /dev/llm`), from the small C client `llmcat`, or from any language
  that can open a file. No SDK, no sockets, no HTTP.
- **Runs llama.cpp natively on QNX 8.0.** llama.cpp and ggml are cross-compiled with the QNX SDP 8.0 toolchain and run
  CPU inference in a QNX 8.0 guest under QEMU/KVM. Demo model: Qwen2.5-0.5B-Instruct (q4_0). `devllm` batches every
  active reader into one forward pass, so with 16 clients at once it generated **169 tokens/s in aggregate** on 6 vCPUs
  (about 10 tok/s per client, first token after a median 0.28 s). One stream on its own runs at about 60–68 tok/s, the
  memory-bandwidth limit for a single sequence. No llama.cpp patches were needed.
- **Runs a hard real-time servo next to it.** `rt_servo` drives a simulated two-link robot arm (inverse kinematics plus
  two PID joint servos) at 1 kHz with a 500 µs deadline, released by a kernel timer pulse at `SCHED_FIFO` priority 80 on
  its own core. Every cycle is measured against its ideal release time and logged.
- **Proves the two coexist.** Three scenarios, 5 minutes (300,000 cycles) each: A, servo alone;
  B, the model answering 16 clients nonstop on the other six cores; C, the model on every core including the servo's,
  where only priority protects the loop. The host tool `rtstat` turns the logs into a table and timelines with the
  model's generation windows shaded.

Results in the QNX 8.0 guest (7 vCPUs, `results/qnx-run4`):

| scenario | cycles | deadline misses | wake p50 | wake p99.9 | wake max |
|---|---:|---:|---:|---:|---:|
| A: servo alone | 300,000 | 0 | 42 µs | 61 µs | 402 µs |
| B: + LLM fenced off the servo core | 299,998 | 5 | 40 µs | 84 µs | 790 µs |
| C: + LLM on every core | 299,960 | 49 | 51 µs | 96 µs | 858 µs |

With the model generating 169 tokens/s nonstop and fenced off the control core, the servo missed 5 deadlines in
300,000 cycles (0.002%). Its p99.9 wake latency rose from 61 to 84 µs, against a 500 µs deadline. The 5 are scattered
single misses, and each lines up in time with the Linux host preempting one of the LLM's vCPUs. With the model also on
the servo's core (C), priority alone kept the median and p99 flat, but late cycles rose to 49, most of them in one
3-second burst. That is the case for the fence.

These are numbers from a QNX 8.0 guest under KVM on a shared x86_64 Linux host, not certified hardware.

For contrast, the same code on Linux as an unprivileged user (`SCHED_OTHER`, because `SCHED_FIFO` was refused), 60 s per
scenario: 546 misses alone, 1,685 with the model fenced off the core, 2,190 with the model on every core; worst wake
latency 3.5 ms, 6.8 ms and 10.1 ms. That is a general-purpose scheduler without real-time priority, not a claim about
Linux with `SCHED_FIFO` or PREEMPT_RT, which we did not test.

## How we built it

- **One portable core, one thin platform layer.** Everything outside `src/platform/` is plain C11/POSIX.
  `src/platform/platform_qnx.c` holds the QNX specifics: `ChannelCreate`/`ConnectAttach` + `SIGEV_PULSE_INIT` +
  `timer_create`/`timer_settime` (one-shot, absolute, `TIMER_PRECISE`) for the release, `MsgReceivePulse` to wait for it,
  `ThreadCtl(_NTO_TCTL_RUNMASK)` to pin the servo, `pthread_cluster_set_and_inherit()` so every llama.cpp worker joins a
  startup-defined cluster that excludes the control core, `mlockall`. A Linux back end (`platform_posix.c`) let us build and test the
  rest before the SDP arrived.
- **The resource manager.** `src/devllm/frontend_resmgr.c`: `resmgr_attach` for `/dev/llm`, a custom OCB per open
  that carries a session, `io_write` with `resmgr_msgget`, `io_read` that drops the attribute lock while it waits for
  tokens and replies with `MsgReply`, and a dispatch thread pool. Message passing gives priority inheritance for free.
- **The model.** `src/llm/llm_llama.cpp` uses only llama.cpp's public `llama.h` API (chat template, tokenize, decode,
  sample). One generator thread serves up to 16 readers at once with continuous batching: each step decodes one token
  for every active stream, plus the prompts of newly arrived ones, in a single `llama_decode` call over separate
  sequences in the KV cache. Greedy output is identical to serving them one at a time.
- **Cross-build and boot.** `cmake/qnx-x86_64.toolchain.cmake` (`qcc`/`q++`, `gcc_ntox86_64`), `qnx/build-qnx.sh`
  (clones llama.cpp at a pinned commit, applies `qnx/patches/`), `qnx/make-image.sh` plus `qnx/snippets/*.custom` for
  `mkqnximage`, and `docker/run-qemu.sh` to boot the image under KVM in a container.
  No llama.cpp patches were needed at the pinned commit: ggml's Linux-only paths are guarded, and QNX takes the POSIX ones.
  The image defines the `llm:0x7e` cluster (CPUs 1–6) through a small custom mkqnximage option (`qnx/opt_scripts/opt_clusters`), and
  `docker/run-qemu.sh` + `docker/pin-vcpus.sh` set up the host side (see Challenges).
- **Measurement.** Release times are ideal (`first + k × period`) so drift can't hide. No I/O in the loop: samples go into
  a preallocated buffer and a fixed histogram. `devllm --token-log` timestamps every token on the same monotonic clock, and
  `rtstat` (Rust, zero dependencies) splits cycles into "model generating" and "model idle", writes tables and draws SVG
  timelines. The arm model makes late cycles visible as millimetres of tracking error.
- **Tests.** `tests/test_core.c` covers the `/dev/llm` protocol (with a fake generator), the statistics and the arm model.
  `test_core` passes on QNX 8.0.

## Challenges we ran into

- **Building before we could build.** The SDP license and install were the critical path, so the code was split so that
  everything except two small files could be developed and measured on Linux first, and the QNX files were written
  against the documentation. On target, the biggest change was in the timer: a periodic `it_interval` timer drifted
  against `CLOCK_MONOTONIC` in the guest, so each release is now a one-shot absolute timer re-armed at the ideal release
  time. A tick-alignment step keeps releases just ahead of the guest's 1 ms tick.
- **Measuring honestly inside a VM.** A vCPU is an ordinary host thread. When the host deschedules it, the guest sees a
  late wake-up that no guest OS can prevent. We measure the servo alone first and report the model's *added* effect,
  and we say plainly that it's a KVM guest on a shared host. Our first QNX run showed how much this matters: 426 misses
  with the servo alone, and 4,415 with the model fenced off. Fencing made it worse because the idle control vCPU was being
  halted and slowly re-woken by the host. Two host settings fixed it: `-overcommit cpu-pm=on`, so an idle vCPU halts inside
  the guest, and one host core per vCPU, with the servo's vCPU alone at nice −20. Misses fell to 11, 12 and 42.
- **Throughput without losing the deadline.** Batching 16 clients took generation from 45 to 169 tokens/s, but B rose to
  52 misses (A: 29). The servo's own compute never exceeded 46 µs. In every late cycle its vCPU had stopped for 0.5–6 ms.
  We logged each vCPU thread's host run-queue wait and lined it up with the misses: the host was preempting the *other*
  vCPUs for up to 137 ms, and a guest vCPU that is descheduled can hold up the servo's CPU (a held kernel lock, an IPI). The cause was
  Docker's default cgroup weight, shared by all seven vCPU threads, so on each core a vCPU counted for about a seventh of
  any other container's thread. Raising `--cpu-shares` to its maximum (no root needed) brought it to 0 / 5 / 49.
- **A device file without root on Linux.** The Linux stand-in can't create a character device, so it uses a unix
  socket with the same protocol, and `llmcat` speaks to both.
- **Blocking readers in a resource manager.** A reader that waits for tokens must not hold the attribute lock, or one
  slow client stalls every other client.
- **QNX 8.0 runmasks must match a cluster.** Fencing llama.cpp onto CPUs 1–3 with a 0xe runmask failed with EINVAL.
  In QNX 8.0 a runmask must equal a scheduling cluster (one CPU, all CPUs, or one defined at boot). We define
  `llm:0xe` with the startup program's `-c` option and have `devllm` join it, and its worker threads inherit it.

## Accomplishments that we're proud of

- An LLM that is just a file: `echo` and `cat` are a complete client.
- A measurement method that would catch us if we were wrong: ideal release times, every cycle logged, generation
  windows overlaid, and a physical consequence (tracking error) for every miss.
- Case B: the model serving 16 clients at 169 tokens/s cost the 1 kHz loop 5 deadline misses in 300,000 cycles (0 with the servo alone).
- Case C: the model is allowed onto the control core on purpose, and priority alone kept the median at 51 µs and p99.9 at
  96 µs against a 500 µs deadline.
- llama.cpp running natively on QNX 8.0 with no patches: about 60 tokens/s for one stream, 169 tokens/s across 16.
- Everything is reproducible from the repo: build scripts, image snippets, the QEMU runner, raw summaries and plots.

## What we learned

- On a general-purpose scheduler without real-time priority, even a servo running alone misses deadlines on a busy host
  (546 in a minute in our Linux baseline), and an LLM generating on every core raised that to 2,190. Fencing the model off the core (1,685) helps, but doesn't fix it.
- QNX's building blocks map directly onto the problem: the release is a kernel pulse, protection is priority, and isolation
  is a runmask that threads inherit, so a third-party library's worker threads obey it without being modified.
- The resource-manager model is a natural way to offer an AI service on an embedded system: the model becomes a
  path-space service like a serial port, with permissions and priority inheritance from the OS.
- QNX 8.0's scheduling clusters make CPU fencing a boot-time design decision rather than an ad-hoc mask. That fits a
  controller well: the control core and the "AI cores" are named in the image.
- In a VM, the hypervisor configuration is part of the real-time budget: the same guest went from 4,415 to 12 misses
  with two host settings, and from 52 to 5 at full LLM load by fixing one cgroup weight.

## What's next

- Deferred replies in the resource manager (reply from the generator thread instead of holding a pool thread per reader),
  and `io_notify` so `select()`/`ionotify()` work on `/dev/llm`.
- Adaptive partitioning budgets for the model's threads.
- Root-level host isolation (`isolcpus`, `nohz_full`, fencing host services off the VM's cores), drafted in
  `docs/HOST_ISOLATION.md`, to remove the last host-caused misses.
- Real hardware: the same code on a Raspberry Pi 5 with the QNX quick-start image, without the virtualization layer.
- Operator features on top of `/dev/llm`: summarising the servo's fault log, voice commands with a local speech model.

## Built with

`qnx` `qnx-8.0` `qnx-sdp` `qnx-everywhere` `c` `c++` `rust` `llama.cpp` `ggml` `qemu` `kvm` `docker` `cmake` `posix` `resource-manager` `real-time`

## Links

- Code (public, MIT): https://github.com/CarterCole/[[REPO NAME]]
- Demo video (YouTube, public, under 3 minutes): [[YOUTUBE URL]]
- Project page (optional, only if Carter hosts `site/`): [[SITE URL or remove]]
- Upstream llama.cpp: https://github.com/ggml-org/llama.cpp (cloned at build time, not vendored)

## QNX evidence (for the description or a "Try it out" note)

- `src/devllm/frontend_resmgr.c`: resource manager (`resmgr_attach`, custom OCB, `io_read`/`io_write`, thread pool)
- `src/platform/platform_qnx.c`: `SIGEV_PULSE_INIT`, `timer_create`, `MsgReceivePulse`, `ThreadCtl` runmask, `pthread_cluster_set_and_inherit`
- `qnx/opt_scripts/opt_clusters`: mkqnximage option that adds `startup-x86 -c llm:0x7e`
- `cmake/qnx-x86_64.toolchain.cmake`, `qnx/build-qnx.sh`: SDP 8.0 cross-build (`qcc`/`q++`, `gcc_ntox86_64`)
- `qnx/snippets/*.custom`, `qnx/make-image.sh`: `mkqnximage` image with the binaries, model and boot-time start of `devllm`
- `docker/run-qemu.sh`, `docker/pin-vcpus.sh`: QEMU/KVM runner and host-side vCPU isolation
- `results/qnx-run4/`: guest logs, rtstat table, `jitter.png`, token logs; `qnx-run3/`: before the cgroup-weight fix;
  `qnx-run2/`: single stream on 4 vCPUs; `qnx-run1/`: before host tuning
- Build and run instructions: `docs/INSTALL.md`, `docs/RUNNING.md`. Target: QNX 8.0, QEMU x86_64 under KVM; toolchain: QNX SDP 8.0.

---

## Carter must confirm

Before pasting any of this into Devpost:

- [x] SDP 8.0 installed; the project built with `qcc` and ran in the QNX 8.0 guest (Dec 12).
- [ ] Fill `[[REPO NAME]]` and `[[YOUTUBE URL]]`; search the text for `[[` before submitting.
- [x] Headline numbers (0 / 5 / 49 late, 169 tok/s aggregate) match `results/qnx-run4`. Per-stream speed is stated
      separately (about 60 tok/s alone, about 10 tok/s each with 16 at once). C is reported with its tail.
- [x] llama.cpp needed no patches. `devllm --fake` was not used in any QNX result. Keep it out of the video too, or say so.
- [ ] Repo name chosen, a **new** public repo created under CarterCole (not a fork), MIT license visible in the About
      section, README build/run instructions name QNX 8.0, the QEMU x86_64 target and the SDP toolchain.
- [ ] Video under 3:00, **public** on YouTube, shows the QNX guest (`uname -a` on screen), no music with unclear rights,
      no logos. Any Linux stand-in clip used is short and keeps its "LINUX STAND-IN – NOT QNX" banner.
- [ ] Category: Robotics & Medical.
- [ ] Eligibility statements on the form are true (age, country, no QNX/BlackBerry or Devpost funding or contract).
- [ ] Team list: Carter Cole only (or add teammates).
- [ ] Submitted by **Tue Dec 15, 10:00 AM CT** (hard deadline 1:00 PM CT).
