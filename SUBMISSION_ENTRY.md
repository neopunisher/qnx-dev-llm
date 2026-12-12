# Devpost entry text: /dev/llm

Paste-ready text for the Devpost form. Everything in `[[...]]` must be filled from the **QNX** run
(`results/qnx-run1/`) or removed before submitting. Linux numbers appear only where they are labelled as Linux.
Written Dec 10, 2026, before the QNX SDP was installed: as of now nothing has run on QNX.

---

## Project name

/dev/llm: an LLM that can't make a robot arm late

## Tagline (≤ 200 characters)

llama.cpp ported to QNX 8.0 as a resource manager at /dev/llm, running beside a 1 kHz robot-arm servo that must never miss its 500 µs deadline.

(143 characters.)

## Category and bonus

- **Category:** Robotics & Medical ("real-time applications where timing, safety, or reliability is critical").
- **Bonus prize considered:** Best Use of QNX-specific Technologies (resource manager, message passing with priority
  inheritance, kernel timer pulses, runmasks, `mkqnximage` boot snippets). Judged across all categories; nothing extra to select unless the form asks.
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
  CPU inference in a QNX 8.0 guest under QEMU/KVM. Demo model: Qwen2.5-0.5B-Instruct (q4_k_m).
  [[FILL AFTER QNX RUN: tokens/s in the guest with 3 vCPUs]]
- **Runs a hard real-time servo next to it.** `rt_servo` drives a simulated two-link robot arm (inverse kinematics plus
  two PID joint servos) at 1 kHz with a 500 µs deadline, released by a kernel timer pulse at `SCHED_FIFO` priority 80 on
  its own core. Every cycle is measured against its ideal release time and logged.
- **Proves the two coexist.** Three scenarios, each [[FILL AFTER QNX RUN: duration, e.g. 5 minutes]]: A, servo alone;
  B, the model generating nonstop on the other cores; C, the model generating on every core including the servo's,
  where only priority protects the loop. The host tool `rtstat` turns the logs into a table and timelines with the
  model's generation windows shaded.

Results in the QNX 8.0 guest:

| scenario | cycles | deadline misses | wake p99.9 | wake max |
|---|---:|---:|---:|---:|
| A: servo alone | [[FILL AFTER QNX RUN]] | [[FILL AFTER QNX RUN]] | [[FILL AFTER QNX RUN]] | [[FILL AFTER QNX RUN: max latency]] |
| B: + LLM fenced off the servo core | [[FILL AFTER QNX RUN]] | [[FILL AFTER QNX RUN]] | [[FILL AFTER QNX RUN]] | [[FILL AFTER QNX RUN: max latency]] |
| C: + LLM on every core | [[FILL AFTER QNX RUN]] | [[FILL AFTER QNX RUN]] | [[FILL AFTER QNX RUN]] | [[FILL AFTER QNX RUN: max latency]] |

[[FILL AFTER QNX RUN: one sentence, e.g. "The model added zero misses in B and C compared with A, while generating N% of the time." Only if true.]]

These are numbers from a QNX 8.0 guest under KVM on a shared x86_64 Linux host, not certified hardware.

For contrast, the same code on Linux as an unprivileged user (`SCHED_OTHER`, because `SCHED_FIFO` was refused), 60 s per
scenario: 546 misses alone, 1,685 with the model fenced off the core, 2,190 with the model on every core; worst wake
latency 3.5 ms, 6.8 ms and 10.1 ms. That is a general-purpose scheduler without real-time priority, not a claim about
Linux with `SCHED_FIFO` or PREEMPT_RT, which we did not test.

## How we built it

- **One portable core, one thin platform layer.** Everything outside `src/platform/` is plain C11/POSIX.
  `src/platform/platform_qnx.c` holds the QNX specifics: `ChannelCreate`/`ConnectAttach` + `SIGEV_PULSE_INIT` +
  `timer_create`/`timer_settime` for the release, `MsgReceivePulse` to wait for it, `ThreadCtl(_NTO_TCTL_RUNMASK)` to pin the
  servo, `ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET_INHERIT)` so every llama.cpp worker inherits a mask that excludes the
  control core, `ClockPeriod` for the tick, `mlockall`. A Linux back end (`platform_posix.c`) let us build and test the
  rest before the SDP arrived.
- **The resource manager.** `src/devllm/frontend_resmgr.c`: `resmgr_attach` for `/dev/llm`, a custom OCB per open
  that carries a session, `io_write` with `resmgr_msgget`, `io_read` that drops the attribute lock while it waits for
  tokens and replies with `MsgReply`, and a dispatch thread pool. Message passing gives priority inheritance for free.
- **The model.** `src/llm/llm_llama.cpp` uses only llama.cpp's public `llama.h` API (chat template, tokenize, decode,
  sample). One generator thread runs jobs in FIFO order; any number of readers stream concurrently.
- **Cross-build and boot.** `cmake/qnx-x86_64.toolchain.cmake` (`qcc`/`q++`, `gcc_ntox86_64`), `qnx/build-qnx.sh`
  (clones llama.cpp at a pinned commit, applies `qnx/patches/`), `qnx/make-image.sh` plus `qnx/snippets/*.custom` for
  `mkqnximage`, and `docker/run-qemu.sh` to boot the image under KVM in a container.
  [[FILL AFTER QNX RUN: list any llama.cpp patches that were needed, or "no patches were needed"]]
- **Measurement.** Release times are ideal (`first + k × period`) so drift can't hide. No I/O in the loop: samples go into
  a preallocated buffer and a fixed histogram. `devllm --token-log` timestamps every token on the same monotonic clock, and
  `rtstat` (Rust, zero dependencies) splits cycles into "model generating" and "model idle", writes tables and draws SVG
  timelines. The arm model makes late cycles visible as millimetres of tracking error.
- **Tests.** `tests/test_core.c` covers the `/dev/llm` protocol (with a fake generator), the statistics and the arm model.
  [[FILL AFTER QNX RUN: "test_core passes on QNX 8.0" once it does]]

## Challenges we ran into

- **Building before we could build.** The SDP license and install were the critical path, so the code was split so that
  everything except two small files could be developed and measured on Linux first, and the QNX files were written
  against the documentation. [[FILL AFTER QNX RUN: what had to change in platform_qnx.c / frontend_resmgr.c once qcc saw them]]
- **Measuring honestly inside a VM.** A vCPU is an ordinary host thread. When the host deschedules it, the guest sees a
  late wake-up that no guest OS can prevent. We measure the servo alone first and report the model's *added* effect,
  and we say plainly that it's a KVM guest on a shared host. [[FILL AFTER QNX RUN: what case A showed, and any host
  pinning used]]
- **A device file without root on Linux.** The Linux stand-in can't create a character device, so it uses a unix
  socket with the same protocol, and `llmcat` speaks to both.
- **Blocking readers in a resource manager.** A reader that waits for tokens must not hold the attribute lock, or one
  slow client stalls every other client.
- [[FILL AFTER QNX RUN: llama.cpp porting issues, if any]]

## Accomplishments that we're proud of

- An LLM that is just a file: `echo` and `cat` are a complete client.
- A measurement method that would catch us if we were wrong: ideal release times, every cycle logged, generation
  windows overlaid, and a physical consequence (tracking error) for every miss.
- Case C: the model is allowed onto the control core on purpose, and [[FILL AFTER QNX RUN: result]].
- [[FILL AFTER QNX RUN: llama.cpp running natively on QNX 8.0 in our build]]
- Everything is reproducible from the repo: build scripts, image snippets, the QEMU runner, raw summaries and plots.

## What we learned

- On a general-purpose scheduler without real-time priority, even a servo running alone misses deadlines on a busy host
  (546 in a minute in our Linux baseline), and an LLM generating on every core raised that to 2,190. Fencing the model off the core (1,685) helps, but doesn't fix it.
- QNX's building blocks map directly onto the problem: the release is a kernel pulse, protection is priority, and isolation
  is a runmask that threads inherit, so a third-party library's worker threads obey it without being modified.
- The resource-manager model is a natural way to offer an AI service on an embedded system: the model becomes a
  path-space service like a serial port, with permissions and priority inheritance from the OS.
- [[FILL AFTER QNX RUN: something learned from the port itself]]

## What's next

- Deferred replies in the resource manager (reply from the generator thread instead of holding a pool thread per reader),
  and `io_notify` so `select()`/`ionotify()` work on `/dev/llm`.
- Adaptive partitioning budgets for the model's threads.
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
- `src/platform/platform_qnx.c`: `SIGEV_PULSE_INIT`, `timer_create`, `MsgReceivePulse`, `ThreadCtl` runmasks, `ClockPeriod`
- `cmake/qnx-x86_64.toolchain.cmake`, `qnx/build-qnx.sh`: SDP 8.0 cross-build (`qcc`/`q++`, `gcc_ntox86_64`)
- `qnx/snippets/*.custom`, `qnx/make-image.sh`: `mkqnximage` image with the binaries, model and boot-time start of `devllm`
- `docker/run-qemu.sh`: QEMU/KVM runner
- `results/qnx-run1/`: [[FILL AFTER QNX RUN: guest logs, table, SVGs]]
- Build and run instructions: `docs/INSTALL.md`, `docs/RUNNING.md`. Target: QNX 8.0, QEMU x86_64 under KVM; toolchain: QNX SDP 8.0.

---

## Carter must confirm

Before pasting any of this into Devpost:

- [ ] SDP 8.0 installed and the project **actually built with `qcc` and ran in the QNX 8.0 guest**. If it didn't, rewrite
      "What it does" and the title instead of filling placeholders.
- [ ] Every `[[...]]` filled from `results/qnx-run1/` (or the sentence removed). Search the text for `[[` before submitting.
- [ ] The "zero added misses" sentence is used **only** if B and C really match A in the QNX data.
- [ ] Whether llama.cpp needed patches (and that any are in `qnx/patches/`), and whether the `devllm --fake` fallback was
      used anywhere in the video (if so, say so).
- [ ] Repo name chosen, a **new** public repo created under CarterCole (not a fork), MIT license visible in the About
      section, README build/run instructions name QNX 8.0, the QEMU x86_64 target and the SDP toolchain.
- [ ] Video under 3:00, **public** on YouTube, shows the QNX guest (`uname -a` on screen), no music with unclear rights,
      no logos. Any Linux stand-in clip used is short and keeps its "LINUX STAND-IN – NOT QNX" banner.
- [ ] Category: Robotics & Medical.
- [ ] Eligibility statements on the form are true (age, country, no QNX/BlackBerry or Devpost funding or contract).
- [ ] Team list: Carter Cole only (or add teammates).
- [ ] Submitted by **Tue Dec 15, 10:00 AM CT** (hard deadline 1:00 PM CT).
