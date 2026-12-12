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
#   QNX_SMP   vCPUs (default 4)        QNX_MEM  RAM (default 4G)
#   SSH_PORT  host port -> guest :22 (default 2222, bound to 127.0.0.1)
#   QNX_CPU   QEMU -cpu value (default host,+invtsc: an invariant TSC makes
#             QEMU publish the TSC/LAPIC rates in the hypervisor CPUID leaf, so
#             QNX's startup-x86 uses them instead of calibrating; a miscalibrated
#             TSC made CLOCK_MONOTONIC and timer ticks drift apart by 0.19%)
#   QNX_CPUSET  host cores for the container, e.g. 8-11 (default: unpinned);
#             pinning keeps vCPU threads off busy cores (PLAN.md risk R4)
#   HEADLESS  1 = run detached, serial console to IMAGE_OUTPUT_DIR/qemu.out
#             (container name qnx-qemu; stop with `docker rm -f qnx-qemu`)
#
# Interactive mode: the serial console is this terminal; Ctrl-A x quits QEMU.
set -euo pipefail
OUT=$(readlink -f "${1:?mkqnximage output dir}"); shift
IMAGE=${QNX_QEMU_IMAGE:-cartertech/qnx-qemu}
SMP=${QNX_SMP:-4}
MEM=${QNX_MEM:-4G}
SSH_PORT=${SSH_PORT:-2222}
HEADLESS=${HEADLESS:-0}
CPUSET=${QNX_CPUSET:-}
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
  run=(docker run --rm -it)
  console=(-nographic -serial mon:stdio)
fi

# -cpu host: AVX2/FMA visible to ggml; -smp 4: cpu0 servo, cpu1-3 llama.cpp.
[ -n "$CPUSET" ] && run+=(--cpuset-cpus "$CPUSET")
exec "${run[@]}" --device /dev/kvm \
  -p "127.0.0.1:${SSH_PORT}:${SSH_PORT}" \
  -v "$OUT":/work \
  "$IMAGE" \
  -enable-kvm -cpu "$CPU" -smp "$SMP" -m "$MEM" \
  -kernel /work/ifs.bin \
  -drive file=/work/disk-qemu.vmdk,if=ide,id=drv0 \
  -netdev "user,id=net0,hostfwd=tcp:0.0.0.0:${SSH_PORT}-:22" \
  -device "virtio-net-pci,netdev=net0,mac=$MAC" \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  "${console[@]}" "$@"
