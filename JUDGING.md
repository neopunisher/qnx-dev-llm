# Judging: official criteria and how this entry meets them

Source: the official rules and overview page of the QNX Global Hackathon on Devpost. I read them on Dec 10, 2026:
- Overview: https://qnx.devpost.com/
- Official rules, section 6 "Judges & Criteria": https://qnx.devpost.com/rules
- Press release with the same four criteria in brief: https://www.newswire.com/news/qnx-launches-global-developer-hackathon-with-50-000-in-prizes-to-accelerate

## How judging works (official)

- **Stage one, pass/fail:** does the project "reasonably fit the theme" and "reasonably apply the required APIs/SDKs", meaning QNX 8.0? It has to *genuinely build for or run on QNX 8.0*. Naming QNX in the README is not enough.
- **Stage two:** four **equally weighted** criteria (below). Ties are broken by the first criterion, then the second, and so on, so Technological Implementation decides ties.
- Judges "are not required to test the Project" and may judge only from the text description, images and video. **The video and description carry the score.**
- The rules say judging "may utilize expert panels, peer review, automated AI-driven analysis, or any combination". A clear, verifiable description that points to exact files matters.
- Judging period: Jan 15 to Jan 29, 2027. Winners are announced around Feb 4, 2027.

## The four criteria

### 1. Technological Implementation
> "How well is the project built, and how effectively does it use QNX 8.0? Does the code reflect real engineering effort and a working, non-trivial implementation that genuinely builds for or runs on QNX?"

How we meet it:
- llama.cpp is cross-compiled with the SDP toolchain (`cmake/qnx-x86_64.toolchain.cmake`, `qnx/build-qnx.sh`) and runs natively in a QNX 8.0 guest. Patches, if any, are kept in `qnx/patches/`.
- QNX-native code, not POSIX dressed up: a **resource manager** (`src/devllm/frontend_resmgr.c`: `resmgr_attach`, custom OCB via `iofunc_funcs_t`, `io_read`/`io_write`, dispatch thread pool), a **kernel timer pulse** release (`timer_create` + `SIGEV_PULSE_INIT` + `MsgReceivePulse`), and **runmask** CPU fencing (`ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET_INHERIT)`) in `src/platform/platform_qnx.c`.
- Engineering evidence: unit tests (`tests/test_core.c`) run on both targets; every servo cycle is logged; measurement tooling is included (`tools/rtstat`).
- To do before submission: the QNX files are currently **untested** (no SDP yet). The score depends on M2 and M3 in `PLAN.md` landing.

### 2. Design
> "Does the project deliver a complete, coherent product experience, not just a technical proof of concept?"

How we meet it:
- A single, coherent story: *an operator assistant built into a robot-arm controller that can never disturb the motion loop*.
- A Unix-native interface: `/dev/llm` works from a shell (`echo … > /dev/llm; cat /dev/llm`), from C (`llmcat`) and from any language that can open a file, with no SDK or sockets.
- A live status line from the servo, plus generated plots (`rtstat … --svg`) that make the result visible at a glance.
- One-command build and boot scripts for judges who want to reproduce it (`qnx/build-qnx.sh`, `qnx/make-image.sh`, `docker/run-qemu.sh`).

### 3. Potential Impact
> "Does the project make a credible, specific case for solving a real problem in a market QNX serves or wants to serve, and does it show why a real-time foundation like QNX is the right choice for it?"

How we meet it:
- The real problem: robotics and medical-device makers want on-device language models (operator Q&A, log summaries, voice commands) without a second computer and without risking the control loop. Today that usually means a separate SoC or a hypervisor partition.
- Why QNX: the demo shows that priority-preemptive scheduling, kernel pulses and runmasks let an LLM saturate the other cores (case B), and even share the control core (case C), while the 1 kHz servo keeps its deadline. The Linux runs in `results/` show the contrast: an unprivileged general-purpose scheduler misses deadlines under the same load.
- Honest framing: the numbers come from a QEMU/KVM guest, not certified hardware. The video says so.

### 4. Innovation & AI Creativity
> "Is this a creative, non-obvious use of QNX and does the team show genuine understanding of the problem space they're working in?"

How we meet it:
- Treating an LLM as a **resource manager** is a non-obvious, very QNX use of the microkernel model: the model becomes a path-space service like a serial port.
- Understanding of the problem: the deadline measurement is against ideal release times, the loop does no I/O, there is a per-cycle log, LLM-active and LLM-idle windows are separated, and host virtualization noise is acknowledged rather than hidden.
- The servo is a real controller (inverse kinematics plus PID). Late cycles feed back into the plant model, so a deadline miss shows up as tracking error, not just as a number.

## Bonus prizes this entry is eligible for (official)

- **Best Use of QNX-specific Technologies** (US$3,500). The rules name "native message passing, resource managers, microkernel architecture, startup and boot customization, real-time services" as examples. This entry uses resource managers, message-passing priority inheritance, pulses/timers, runmasks and `mkqnximage` boot snippets. **This is the best-fit bonus.**
- Grand Prize (US$10,000) and Community Choice are open to every eligible submission.
- Best Codelab/Tutorial (US$3,500) needs a separate codelab URL. A short "Write your first resource manager: /dev/llm" codelab is possible only if time is left after M5. It is not planned.

## Category decision (one per submission, official list)

| Category | Fit | Notes |
|---|---|---|
| **Robotics & Medical**: "Real-time applications where timing, safety, or reliability is critical." | **Best fit** | The servo-plus-LLM coexistence story is exactly this. |
| Open-Source Contribution & Ports | Good fit | Requires a **new** repository created in the submission period (not a fork), upstream referenced by URL, patches and QNX build files included, and the upstream URL and any PR URL given on the form. Our repo layout already complies. Weaker pick if the qnx-ports `llama.cpp` fork means llama.cpp already counts as ported. |
| Developer Tooling & Host Tools | Weak | `rtstat` is host tooling but not the main contribution. |

Recommendation: **Robotics & Medical**. The bonus prize for QNX-specific technologies is judged across all categories.
