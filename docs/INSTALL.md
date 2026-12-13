# Install and build

Two paths:

1. **QNX 8.0 in QEMU/KVM** (the real target). Needs the QNX SDP 8.0 from a free QNX Everywhere license.
   **Status, Dec 12, 2026: tested** (SDP 8.0, QEMU x86_64 under KVM on the dev host).
2. **Linux stand-in** (development and baseline numbers). Same core code with a Linux back end. Tested on the dev host.

| | QNX 8.0 target | Linux stand-in |
|---|---|---|
| OS | QNX 8.0 (QNX Everywhere), x86_64 | Ubuntu, Linux 7.0, x86_64 |
| Runs in | QEMU/KVM guest (7 vCPU, 6 GB) in Docker | the host directly |
| Toolchain | QNX SDP 8.0 `qcc`/`q++`, `gcc_ntox86_64`, `cmake/qnx-x86_64.toolchain.cmake` | system gcc/g++, CMake ≥ 3.16 |
| `/dev/llm` front end | resource manager (`src/devllm/frontend_resmgr.c`) | unix socket (`src/devllm/frontend_sock.c`) |
| Servo timer | `timer_create` + `SIGEV_PULSE` (`src/platform/platform_qnx.c`) | `clock_nanosleep(TIMER_ABSTIME)` (`src/platform/platform_posix.c`) |

## Common prerequisites

- CMake ≥ 3.16, git, a C11 and C++17 compiler.
- llama.cpp source, **not vendored**. Upstream: https://github.com/ggml-org/llama.cpp. The measured build used commit
  `c5023daf6`. `qnx/build-qnx.sh` clones it into `third_party/` (gitignored).
- A small GGUF model. We use `qwen2.5-0.5b-instruct-q4_0.gguf` (~430 MB, from
  https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF) for the QNX runs (q4_k_m works too, about 20% slower) and
  `qwen2.5-1.5b-instruct-q4_k_m.gguf` for the Linux measurement run. Models are never committed (`*.gguf` is gitignored).
- Rust (stable `cargo`) on the host for `tools/rtstat`. It has no dependencies and builds offline.

## Path A: Linux stand-in (dev host)

The dev host is a shared host. Build and run under `nice`, keep work inside `~/hackathons/qnx`, and leave other services alone.

```sh
ssh <host>
cd ~/hackathons/qnx
git clone --filter=blob:none https://github.com/ggml-org/llama.cpp && git -C llama.cpp checkout c5023daf6   # once
cd proj
nice cmake -B build -S . -DCT_LLAMA_DIR=$HOME/hackathons/qnx/llama.cpp \
  -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON
nice cmake --build build -j8
./build/test_core                    # protocol, latency stats and arm model; ends with "all tests passed"
```

Without `-DCT_LLAMA_DIR` you get a build whose `devllm` only supports `--fake` (a canned generator). That is how
`build-fake/` on the dev host was made, and it is useful for protocol work without a model.

Host analyzer (Mac or Linux):

```sh
(cd tools/rtstat && cargo build --release)    # binary: tools/rtstat/target/release/rtstat
```

Real-time scheduling on Linux: `rt_servo` asks for `SCHED_FIFO` 80. As an unprivileged user that is refused and it falls
back to `SCHED_OTHER`, and says so in every log line. That is how the committed Linux numbers were taken. Don't change
rtprio limits on a shared host without asking its owner.

## Path B: QNX SDP 8.0 + QEMU (tested Dec 12, 2026)

### 1. Get the SDP (Carter, by hand)

1. Log in to myQNX and request the free **QNX Everywhere** non-commercial license:
   https://qnx.software/en/developers/get-started/qnx-everywhere . Allow up to an hour for it to appear.
2. Install **QNX Software Center** on the build host, then **QNX SDP 8.0** and the
   `com.qnx.qnx800.quickstart.qemu` package. Default location: `~/qnx800`.
3. Check: `source ~/qnx800/qnxsdp-env.sh && qcc -V` lists `gcc_ntox86_64`.

If the installer refuses the host OS, install inside an `ubuntu:24.04` container with `~/qnx800` bind-mounted
(PLAN.md, risk R1).

### 2. Cross-build

```sh
source ~/qnx800/qnxsdp-env.sh
cd ~/hackathons/qnx/proj
qnx/build-qnx.sh ~/qnx800          # clones llama.cpp at c5023daf6, applies qnx/patches/*.patch, builds build-qnx/
ls qnx/stage/bin                    # rt_servo devllm llmcat test_core (stripped, QNX x86_64 ELF)
```

What the script does: CMake with `-DCMAKE_TOOLCHAIN_FILE=cmake/qnx-x86_64.toolchain.cmake`
(`qcc`/`q++`, `CMAKE_<LANG>_COMPILER_TARGET=gcc_ntox86_64`), `GGML_NATIVE=OFF` (the guest CPU is not the build CPU),
`GGML_OPENMP=OFF` (plain pthreads on both targets), static libraries. Any llama.cpp change the port needs goes in
`qnx/patches/` as a `.patch`; none were needed at the pinned commit.

### 3. Build the runner image (once)

```sh
docker build -t qnx-qemu -f docker/Dockerfile.qemu docker   # ubuntu:24.04 + qemu-system-x86
```

`docker/run-qemu.sh` builds it automatically if it is missing. The host needs `/dev/kvm`.

### 4. Make a bootable image

Either the QSTI quick-start image from the QEMU package (try this first):

```sh
cd ~/qnx800/images/qemu && ./unpack_qemu_image.sh        # per the package's own docs
```

or our own image with the binaries and model baked in (`qnx/snippets/*.custom` add them to `/system` and start
`devllm` at boot, fenced off cpu0 at priority 10):

```sh
MODELS=/path/to/gguf-dir   # wherever your .gguf files live
qnx/make-image.sh $MODELS/qwen2.5-0.5b-instruct-q4_0.gguf    # mkqnximage --type=qemu, cluster llm:0x7e (QNX_SMP=7)
```

### 5. Boot

```sh
docker/run-qemu.sh ~/hackathons/qnx/image/output      # or the QSTI output dir
# serial console is this terminal; Ctrl-A x quits QEMU
ssh -p 2222 root@127.0.0.1                            # from another terminal on the host
```

Defaults (as in `results/qnx-run4`): 7 vCPU (`QNX_SMP`, must match the image's cluster), 6 GB (`QNX_MEM`), host cores
3-8 and 11 with vCPU0 alone on 11 (`QNX_CPUSET`, `QNX_RT_CORE`; set these for CPUs other than a 12-core Ryzen 3900X),
`--cpu-shares` at its maximum (`QNX_CPU_SHARES`), `-overcommit cpu-pm=on`, disk `disk-qemu.vmdk` on IDE (`QNX_DISK`,
`QNX_DRIVE`), NIC `virtio-net-pci` (`QNX_NIC`), guest port 22 forwarded to host 127.0.0.1:2222 (`SSH_PORT`). Use
`HEADLESS=1` to run detached. The single-stream 4-vCPU setup of `results/qnx-run2` is `QNX_SMP=4 QNX_MEM=4G
QNX_CPUSET=8-11` with an image built with `QNX_SMP=4`.

### 6. Copy binaries and model in (QSTI image path)

```sh
scp -P 2222 qnx/stage/bin/* root@127.0.0.1:/data/
scp -P 2222 $MODELS/qwen2.5-0.5b-instruct-q4_0.gguf root@127.0.0.1:/dev/shmem/model.gguf   # /data is small
ssh -p 2222 root@127.0.0.1 /data/test_core        # first thing to run on QNX
```

Then follow `docs/RUNNING.md`.

## Known gaps (Dec 10)

- Never compiled with `qcc`: `src/platform/platform_qnx.c`, `src/devllm/frontend_resmgr.c`, the toolchain file,
  `qnx/*.sh`, `qnx/snippets/*`. Likely fix-ups are listed in PLAN.md, risk R3.
- `docker/run-qemu.sh` was checked only up to SeaBIOS with an empty VM; QNX has not booted in it yet.
- `mkqnximage` partition sizing for a 470 MB model is unverified; copying the model to `/data` over ssh is the fallback.
