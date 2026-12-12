# llama.cpp patches for QNX 8.0

Put any changes llama.cpp needs to build or run on QNX 8.0 here as `git diff`
style `.patch` files against the pinned upstream commit (see `qnx/build-qnx.sh`).
`build-qnx.sh` applies them in name order.

No patches yet: as of the pinned commit, ggml's Linux-only code (CPU affinity,
NUMA, `prctl`) is guarded by `__gnu_linux__` / `__linux__`, so QNX should take
the generic POSIX paths. That has not been checked with a QNX compiler yet.
