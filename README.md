# QNX Global Hackathon

- **Deadline:** Dec 15, 2026, 1:00 PM Central (official: 2:00 PM Eastern)
- **Difficulty:** 3/5
- **Category (recommended):** Robotics & Medical, also eligible for the "Best Use of QNX-specific Technologies" bonus

## Chosen idea

Port llama.cpp to QNX 8.0 and serve it as a resource manager at `/dev/llm`. Demo a real-time control loop that never misses a deadline while the model runs alongside it. Runs in QEMU on GPU TY.

## Rule

Nothing related to power or energy.

## Status (Dec 10)

- Done and tested on Linux: the `/dev/llm` protocol core, the llama.cpp generator, the 1 kHz robot-arm servo with deadline accounting, the unit tests, and the Rust log analyzer. A measured A/B/C run is in `results/README.md`.
- Written but **untested** (no QNX SDP yet): `src/platform/platform_qnx.c`, `src/devllm/frontend_resmgr.c`, `cmake/qnx-x86_64.toolchain.cmake`, `qnx/*.sh`, `qnx/snippets/*`, and the QNX boot in `docker/run-qemu.sh`.
- **Blocking:** Carter needs the QNX SDP 8.0 installed through QNX Everywhere (myQNX account). See `PLAN.md` section 6.

## Documents

- `PLAN.md`: architecture, milestones Dec 10 to 15, risks
- `JUDGING.md`: official judging criteria and how the entry meets them
- `SUBMISSION.md`: official submission checklist, video script, demo steps
- `results/README.md`: measured numbers (Linux stand-in) and smoke tests
- `docs/INSTALL.md`: build on the Linux stand-in (gputy) and the QNX SDP 8.0 + QEMU/KVM path
- `docs/RUNNING.md`: demo commands, the A/B/C scenarios, how to read the results
- `docs/ARCHITECTURE.md`: components, the `/dev/llm` protocol, scheduling and runmask design, data flow
- `SUBMISSION_ENTRY.md`: Devpost text with `[[FILL AFTER QNX RUN]]` placeholders and a final checklist
- `video/SCRIPT.md`: 2:40 narration and shot list (which shots need QNX footage, with exact commands)
- `video/footage/MANIFEST.md`: Linux stand-in demo clips (labelled, gitignored) and how to regenerate them
- `site/`: static landing page (`index.html`, `style.css`, no build step; `site/screenshot.png`). Not deployed.

## Layout

```
src/platform/   platform.h + platform_qnx.c (QNX) / platform_posix.c (Linux)
src/servo/      rt_servo (1 kHz arm servo), arm model, latency stats
src/devllm/     /dev/llm core, QNX resmgr front end, Linux socket front end
src/llm/        llama.cpp generator (public llama.h API)
src/tools/      llmcat client (works on both)
tests/          test_core (protocol, stats, arm)
tools/rtstat/   Rust host tool: log analyzer + SVG timelines
cmake/ qnx/     QNX 8.0 toolchain file, cross-build, mkqnximage snippets
docker/         QEMU/KVM runner image + script
scripts/        linux-demo.sh measurement run
```

## Build and run on Linux (stand-in)

```sh
cmake -B build -S . -DCT_LLAMA_DIR=/path/to/llama.cpp -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON
cmake --build build -j8
./build/test_core
./build/devllm --model qwen2.5-0.5b-instruct-q4_k_m.gguf --path /tmp/devllm.sock &
./build/llmcat -d /tmp/devllm.sock -t "Why must a servo loop meet its deadline?"
./build/rt_servo --duration-s 10 --cpu 0          # status line every second
scripts/linux-demo.sh build model.gguf 60          # full A/B/C measurement
(cd tools/rtstat && cargo build --release)         # analyzer (host)
```

## Build for QNX 8.0 (once the SDP is installed)

```sh
source ~/qnx800/qnxsdp-env.sh
qnx/build-qnx.sh                 # qcc/q++ gcc_ntox86_64, cross-builds llama.cpp + our code
qnx/make-image.sh model.gguf     # mkqnximage --type=qemu with our snippets
docker/run-qemu.sh ~/hackathons/qnx/image/output
```

On GPU TY, the scratch copy and build live in `~/hackathons/qnx/` (`proj/`, `llama.cpp/`).
