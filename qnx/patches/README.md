# llama.cpp patches for QNX 8.0

Put any changes llama.cpp needs to build or run on QNX 8.0 here as `git diff`
style `.patch` files against the pinned upstream commit (see `qnx/build-qnx.sh`).
`build-qnx.sh` applies them in name order.

No patches are needed: at the pinned commit (c5023daf6) llama.cpp and ggml build
with QNX SDP 8.0 `qcc`/`q++` unmodified, because ggml's Linux-only code (CPU
affinity, NUMA, `prctl`) is guarded by `__gnu_linux__` / `__linux__` and QNX takes
the generic POSIX paths. Checked Dec 12, 2026 (build and inference in the guest).
