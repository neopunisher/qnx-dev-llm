#!/usr/bin/env bash
# run-qemu.sh - boot the QNX 8.0 x86_64 image under KVM inside Docker.
#
# usage: docker/run-qemu.sh IMAGE_OUTPUT_DIR [extra qemu args...]
#   IMAGE_OUTPUT_DIR is the `output/` directory written by mkqnximage
#   (qnx/make-image.sh).
#
# The QEMU arguments mirror the SDP's own launcher
# ($QNX_HOST/../common/mkqnximage/qemu/runimage, SDP 8.0): the IFS is passed
# with -kernel, the disk is IDE, the NIC is virtio-net-pci with the MAC that
# mkqnximage baked into the image (read from output/options). The one change
# is networking: runimage wants a host bridge (needs root), so this uses QEMU
# user networking with guest :22 forwarded to the host.
#
# Env overrides:
#   QNX_SMP   vCPUs (default 7)        QNX_MEM  RAM (default 6G)
#   SSH_PORT  host port -> guest :22 (default 2222, bound to 127.0.0.1)
#   QNX_CPU   QEMU -cpu value (default host,+invtsc: an invariant TSC makes
#             QEMU publish the TSC/LAPIC rates in the hypervisor CPUID leaf, so
#             QNX's startup-x86 uses them instead of calibrating; a miscalibrated
#             TSC made CLOCK_MONOTONIC and timer ticks drift apart by 0.19%)
#   QNX_CPUSET  host cores for the container (default 3-8,11, for a Ryzen 9
#             3900X: L3 complexes are cores 0-2, 3-5, 6-8, 9-11). The vCPUs are
#             pinned one per core by docker/pin-vcpus.sh, vCPU0 (the servo CPU)
#             alone on QNX_RT_CORE at nice -20; QNX_PIN=0 skips that.
#   QNX_PIN   1 (default) = pin vCPUs after boot, 0 = leave them floating
#   QNX_RT_CORE  host core for vCPU0 (default 11 with the default cpuset, i.e.
#             the servo alone in its own L3 complex; otherwise the last core).
#             The earlier 4-vCPU setup (results/qnx-run2) was
#             QNX_SMP=4 QNX_MEM=4G QNX_CPUSET=8-11 with an llm:0xe image.
#   QNX_CPU_SHARES  docker --cpu-shares (default 262144, the maximum, which is
#             cgroup v2 cpu.weight 10000). Docker's default weight (100) is shared
#             by every vCPU thread, so on each host core one vCPU counts for
#             about 100/SMP against any other container's thread: busy host
#             services then preempt the LLM vCPUs for up to 137 ms at a time.
#             A QNX vCPU descheduled that way can stall the servo's vCPU too
#             (60-120 s B runs: ~20-30 late cycles per 120 s at weight 100,
#             0-5 at 10000). Revert on a live container with
#             `docker update --cpu-shares 1024 qnx-qemu`.
#   QNX_CGROUP_PARENT  e.g. qnx.slice: run the container in its own systemd
#             slice instead of system.slice, so the host's services can be
#             fenced off the VM cores without touching it (see
#             docs/HOST_ISOLATION.md; that step needs root).
#
# Two host-side settings decide whether the guest can keep a 1 kHz deadline
# (measured on GPU TY, see results/qnx-run2/README.md):
#   -overcommit cpu-pm=on   an idle vCPU executes HLT/MWAIT inside the guest
#                           instead of exiting to KVM and sleeping on the host;
#                           waking a halted vCPU on a loaded host cost up to
#                           ~4 ms (case B: 1.5% misses -> 0.15%)
#   one host core per vCPU  (pin-vcpus.sh) so QEMU's own threads and the other
#                           vCPUs never preempt the servo's vCPU (-> ~0.01%)
# cpu-pm=on means every vCPU thread runs at 100% of its host core even when
# the guest is idle: give the VM cores you don't need for anything else.
#   HEADLESS  1 = run detached, serial console to IMAGE_OUTPUT_DIR/qemu.out
#             (container name qnx-qemu; stop with `docker rm -f qnx-qemu`)
#
# Interactive mode: the serial console is this terminal; Ctrl-A x quits QEMU.
set -euo pipefail
OUT=$(readlink -f "${1:?mkqnximage output dir}"); shift
IMAGE=${QNX_QEMU_IMAGE:-cartertech/qnx-qemu}
SMP=${QNX_SMP:-7}
MEM=${QNX_MEM:-6G}
SSH_PORT=${SSH_PORT:-2222}
HEADLESS=${HEADLESS:-0}
CPUSET=${QNX_CPUSET:-3-8,11}
PIN=${QNX_PIN:-1}
CPU=${QNX_CPU:-host,+invtsc}

[ -e /dev/kvm ] || { echo "/dev/kvm missing" >&2; exit 1; }
[ -f "$OUT/ifs.bin" ] && [ -f "$OUT/disk-qemu.vmdk" ] || { echo "$OUT has no ifs.bin/disk-qemu.vmdk" >&2; exit 1; }
MAC=$(sed -n "s/^OPT_MACADDR='\(.*\)'/\1/p" "$OUT/options")
[ -n "$MAC" ] || { echo "no OPT_MACADDR in $OUT/options" >&2; exit 1; }
docker image inspect "$IMAGE" >/dev/null 2>&1 || \
  docker build -t "$IMAGE" -f "$(dirname "$0")/Dockerfile.qemu" "$(dirname "$0")"

if [ "$HEADLESS" = 1 ]; then
  rm -f "$OUT/qemu.out"
  run=(docker run -d --name qnx-qemu)
  console=(-serial file:/work/qemu.out -display none -monitor none)
else
  run=(docker run --rm -it --name qnx-qemu)
  console=(-nographic -serial mon:stdio)
fi

# -cpu host: AVX2/FMA visible to ggml; cpu0 = servo, cpu1..N-1 = llama.cpp.
[ -n "$CPUSET" ] && run+=(--cpuset-cpus "$CPUSET")
run+=(--cpu-shares "${QNX_CPU_SHARES:-262144}")
[ -n "${QNX_CGROUP_PARENT:-}" ] && run+=(--cgroup-parent "$QNX_CGROUP_PARENT")
if [ "$PIN" = 1 ] && [ -n "$CPUSET" ]; then
  # pin once QEMU has created its vCPU threads (works in both modes)
  RT_CORE=${QNX_RT_CORE:-}
  [ -z "$RT_CORE" ] && [ "$CPUSET" = 3-8,11 ] && RT_CORE=11
  ( sleep 5; "$(dirname "$0")/pin-vcpus.sh" "${CPUSET%%[-,]*}" "$SMP" $RT_CORE >&2 ) &
fi
exec "${run[@]}" --device /dev/kvm \
  -p "127.0.0.1:${SSH_PORT}:${SSH_PORT}" \
  -v "$OUT":/work \
  "$IMAGE" \
  -enable-kvm -cpu "$CPU" -smp "$SMP" -m "$MEM" \
  -overcommit cpu-pm=on -name qnx,debug-threads=on \
  -kernel /work/ifs.bin \
  -drive file=/work/disk-qemu.vmdk,if=ide,id=drv0 \
  -netdev "user,id=net0,hostfwd=tcp:0.0.0.0:${SSH_PORT}-:22" \
  -device "virtio-net-pci,netdev=net0,mac=$MAC" \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  "${console[@]}" "$@"
