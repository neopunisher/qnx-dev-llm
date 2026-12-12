#!/usr/bin/env bash
# pin-vcpus.sh - give each QEMU vCPU thread of the qnx-qemu container its own
# host core, and put the servo's vCPU (CPU 0) alone on the last core at nice -20.
#
# usage: docker/pin-vcpus.sh FIRST_HOST_CORE   (default 8: vCPU1-3 -> 8,9,10,
#        vCPU0 -> 11, QEMU's other threads -> 8-10)
#
# Why: on a shared KVM host a vCPU thread is an ordinary Linux thread. If the
# servo's vCPU shares host cores with QEMU's I/O thread, the other vCPUs or
# other host work, it gets descheduled for milliseconds, which the QNX guest
# can only see as late timer pulses. Measured on GPU TY (60 s, 1 kHz, 500 us
# deadline): with the container merely cpuset to 8-11, 75-263 misses per
# minute; with this pinning, 0-7. Uses `docker exec --privileged` because
# taskset/renice on the container's root-owned threads need CAP_SYS_NICE.
set -euo pipefail
FIRST=${1:-8}
NAME=${QNX_CONTAINER:-qnx-qemu}
docker exec --privileged -i "$NAME" sh -s "$FIRST" <<'IN'
F=$1; RT=$((F + 3)); REST="$F-$((F + 2))"
P=$(pgrep -x qemu-system-x86 | head -1)
for t in /proc/$P/task/*; do
  tid=${t##*/}
  case "$(cat "$t/comm")" in
    "CPU 0/KVM") taskset -pc "$RT" "$tid" >/dev/null; renice -n -20 -p "$tid" >/dev/null ;;
    "CPU 1/KVM") taskset -pc "$F" "$tid" >/dev/null ;;
    "CPU 2/KVM") taskset -pc "$((F + 1))" "$tid" >/dev/null ;;
    "CPU 3/KVM") taskset -pc "$((F + 2))" "$tid" >/dev/null ;;
    *) taskset -pc "$REST" "$tid" >/dev/null ;;
  esac
done
echo "pinned: vCPU0 -> host cpu$RT (nice -20), vCPU1-3 -> $F,$((F + 1)),$((F + 2)), other QEMU threads -> $REST"
IN
