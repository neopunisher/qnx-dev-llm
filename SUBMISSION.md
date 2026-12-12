# Submission: requirements, video script, demo steps

## 1. Official submission requirements

Source: https://qnx.devpost.com/rules (sections 1 and 4) and https://qnx.devpost.com/, read Dec 10, 2026.

**Deadline:** Dec 15, 2026, 2:00 PM Eastern = **1:00 PM Central**. Drafts can be saved on Devpost before then. After the deadline the submission can't be changed. Our target is **10:00 AM CT on Dec 15**.

Checklist (every item is required unless marked):

- [ ] **Project:** a working project that runs on or targets **QNX 8.0 (QNX Everywhere)**, on any supported target **including QEMU**. It must install and run consistently and work as shown in the video. It must be new, or significantly updated, between Nov 2 and Dec 15, 2026.
- [ ] **Public code repo** on GitHub, GitLab or Bitbucket, containing all source, assets and build/run instructions. It must be **open source with a license file detectable in the repo's About section** (we use MIT: `LICENSE`). The repo must show the project **genuinely builds for or runs on QNX 8.0**.
- [ ] **Build and run instructions** that name the **QNX version** (8.0), the **target** (QEMU x86_64 under KVM), and the **toolchain** (QNX SDP 8.0 `qcc`/`q++`, `gcc_ntox86_64`, CMake toolchain file).
- [ ] **Text description** of features and functionality.
- [ ] **Evidence of QNX use**, with the exact files, functions or output named in the description: `src/devllm/frontend_resmgr.c` (resmgr), `src/platform/platform_qnx.c` (pulses, timers, runmask, `ClockPeriod`), `cmake/qnx-x86_64.toolchain.cmake`, `qnx/snippets/*.custom` (mkqnximage), and on-screen QNX runs.
- [ ] **Demo video under 3 minutes**, uploaded to **YouTube and public**, showing the project **running on the device it was built for** (the QNX guest). No third-party trademarks or copyrighted music without permission. Use no music, or music you made yourself. Judges need not watch past 3:00.
- [ ] **One category** selected on the form. Recommended: **Robotics & Medical** (see `JUDGING.md`).
- [ ] Only if entering Open-Source Contribution & Ports: the upstream URL (https://github.com/ggml-org/llama.cpp) and any PR URL. The repo must be a **new repo, not a fork**, referencing upstream by URL. Our layout already does this: llama.cpp is cloned at build time, not vendored.
- [ ] English materials. All submission materials must be in English.
- [ ] Eligibility: 18 or older, not in an excluded country, project not built with funding, a contract or a commercial license from BlackBerry/QNX or Devpost.
- [ ] Keep the repo public and free to test until judging ends (Jan 29, 2027).
- Winners must return forms within the deadline the rules give. Watch email in Feb 2027.

Things that are **not** allowed by our own rules: no music with unclear rights, no other trademarks on screen beyond what is needed to name QNX and llama.cpp.

## 2. Devpost text (draft outline, to finish on Dec 14)

- **Name:** `/dev/llm`: an LLM that can't make a robot arm late
- **Tagline:** llama.cpp ported to QNX 8.0 as a resource manager, next to a 1 kHz servo that never misses its deadline.
- **What it does:** three bullets (the resmgr, the servo, the proof).
- **How we built it:** platform layer, resmgr design, pulses/runmask/FIFO, cross-build, QEMU/KVM.
- **QNX evidence:** the file list from the checklist above.
- **Results:** the table from `rtstat table` for the A/B/C QNX runs and one SVG timeline. State that it is a KVM guest on a shared host.
- **Challenges, what's next:** deferred-reply resmgr, `ionotify`, adaptive partitioning, Raspberry Pi 5.

## 3. Video script (target 2:45; hard limit 3:00)

Record the guest's serial/ssh console and the host terminal with a screen recorder at 1080p, with a large terminal font. Voice-over, no music.

| Time | Shot | Voice-over (key lines) |
|---|---|---|
| 0:00–0:15 | Title card, then a split screen: QNX shell on the left (`uname -a` showing QNX 8.0), servo status line ticking on the right | "This is QNX 8.0 running a robot-arm joint servo at a thousand cycles a second, and a large language model, at the same time, on the same machine." |
| 0:15–0:35 | Diagram from `PLAN.md` (servo on cpu0 at FIFO 80, `/dev/llm` on cpu1–3) | "llama.cpp is cross-compiled with the QNX SDP and wrapped as a resource manager. The model is just a file: `/dev/llm`." |
| 0:35–1:00 | Shell: `echo "Is joint 2 tracking?" > /dev/llm; cat /dev/llm`, then `llmcat -t "List three checks before enabling the arm"`, with tokens streaming | "Any process, in any language, even the shell, can open it, write a prompt and read tokens back." |
| 1:00–1:20 | Code close-up: `resmgr_attach`, `io_read`, `timer_create` with `SIGEV_PULSE`, `ThreadCtl` runmask | "The servo wakes on a kernel timer pulse at priority 80. The model's threads run at priority 10, fenced off the control core with a runmask." |
| 1:20–2:05 | Live: start `rt_servo --duration-s 60` (status line: misses=0), then hammer `/dev/llm` in a loop, then **case C**: restart devllm with `--avoid-cpu -1` so it shares the servo core, and the status line still shows misses=0 | "Now we make it hard: the model uses every core, including the servo's. Priority alone has to protect the loop. Zero misses." |
| 2:05–2:30 | `rtstat` SVG timelines A/B/C (shaded = LLM generating), then the table | "Every cycle is measured against its ideal release time. Worst-case wake latency is X µs against a 500 µs deadline over N thousand cycles, with the model generating Y% of the time." |
| 2:30–2:45 | Honest-numbers card plus closing | "These are QNX numbers inside a KVM guest on a shared Linux host. On Linux, as an ordinary user, the same load misses deadlines. The code is open source. Thanks to QNX Everywhere." |

Fill in X, N and Y from the real QNX runs only. Never put Linux numbers in the QNX shots.

## 4. Demo steps (QNX, once the SDP is installed)

All commands run on GPU TY (`ssh gputy`) unless the prompt shows `qnx#`.

```sh
# 0. one-time: SDP env (Carter installs SDP 8.0 + QSTI QEMU package first)
source ~/qnx800/qnxsdp-env.sh

# 1. cross-build for QNX (clones llama.cpp at the pinned commit into third_party/)
cd ~/hackathons/qnx/proj
qnx/build-qnx.sh ~/qnx800

# 2a. boot the QSTI QEMU image (preferred first try) ...
cd ~/qnx800/images/qemu && ./unpack_qemu_image.sh      # per QSTI docs
~/hackathons/qnx/proj/docker/run-qemu.sh ~/qnx800/images/qemu/qemu/output
# 2b. ... or build our own image with the binaries and model baked in
qnx/make-image.sh /mnt/seagate/Code/models/small/qwen2.5-0.5b-instruct-q4_k_m.gguf
docker/run-qemu.sh ~/hackathons/qnx/image/output

# 3. copy binaries + model in (2a path), guest ssh is forwarded to host :2222
scp -P 2222 qnx/stage/bin/* root@127.0.0.1:/data/
scp -P 2222 /mnt/seagate/Code/models/small/qwen2.5-0.5b-instruct-q4_k_m.gguf root@127.0.0.1:/data/model.gguf

# 4. in the guest
qnx# /data/test_core
qnx# on -p 10 /data/devllm --model /data/model.gguf --avoid-cpu 0 --token-log /data/tokens_B.csv &
qnx# waitfor /dev/llm 60
qnx# echo "Is joint 2 tracking?" > /dev/llm ; cat /dev/llm
qnx# /data/llmcat -t "List three checks before enabling the arm"

# 5. measurement runs (5 min each), same as scripts/linux-demo.sh but on QNX
qnx# /data/rt_servo --cpu 0 --prio 80 --duration-s 300 --label A --log /data/A_cycles.csv     # devllm idle
qnx# (while true; do /data/llmcat "Describe inverse kinematics briefly." >/dev/null; done) &
qnx# /data/rt_servo --cpu 0 --prio 80 --duration-s 300 --label B --log /data/B_cycles.csv
qnx# slay devllm; on -p 10 /data/devllm --model /data/model.gguf --avoid-cpu -1 --token-log /data/tokens_C.csv &
qnx# /data/rt_servo --cpu 0 --prio 80 --duration-s 300 --label C --log /data/C_cycles.csv

# 6. pull logs and plot (host; rtstat builds anywhere with cargo)
scp -P 2222 'root@127.0.0.1:/data/*.csv' results/qnx-run1/
cargo run --release --manifest-path tools/rtstat/Cargo.toml -- report \
   --cycles results/qnx-run1/B_cycles.csv --tokens results/qnx-run1/tokens_B.csv \
   --svg results/qnx-run1/B.svg --title "QNX 8.0: servo + LLM fenced"
cargo run --release --manifest-path tools/rtstat/Cargo.toml -- table results/qnx-run1/*_cycles.csv
```

Notes:
- Untested: steps 1–5 (no SDP yet). The equivalent Linux flow (`scripts/linux-demo.sh`) was run on Dec 10. See `results/README.md`.
- If `docker/run-qemu.sh` can't find a disk, check how `mkqnximage --run` starts QEMU (`bash -x`) and set `QNX_DISK`, `QNX_DRIVE` and `QNX_NIC` to match.
- For the video, run the servo with its status line (no `--quiet`) in one pane and the shell in another.
