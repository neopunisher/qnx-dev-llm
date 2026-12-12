#!/usr/bin/env bash
# pin-vcpus.sh - give each QEMU vCPU thread of the qnx-qemu container its own
# host core, and put the servo's vCPU (CPU 0) alone on the last core at nice -20.
#
# usage: docker/pin-vcpus.sh FIRST_HOST_CORE [NUM_VCPUS] [RT_HOST_CORE]
#   defaults 8, 4 and FIRST+N-1: vCPU1-3 -> host 8,9,10, vCPU0 -> host 11,
#   QEMU's other threads -> 8-10. vCPU k>=1 goes to host core FIRST+k-1.
#   RT_HOST_CORE puts vCPU0 elsewhere, e.g. alone in its own L3 complex (CCX).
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
N=${2:-4}
RTC=${3:-$((FIRST + N - 1))}
NAME=${QNX_CONTAINER:-qnx-qemu}
docker exec --privileged -i "$NAME" sh -s "$FIRST" "$N" "$RTC" <<'IN'
F=$1; N=$2; RT=$3; REST="$F-$((F + N - 2))"
P=$(pgrep -x qemu-system-x86 | head -1)
for t in /proc/$P/task/*; do
  tid=${t##*/}; name=$(cat "$t/comm")
  case "$name" in
    "CPU 0/KVM") taskset -pc "$RT" "$tid" >/dev/null; renice -n -20 -p "$tid" >/dev/null ;;
    "CPU "*"/KVM") k=${name#CPU }; k=${k%/KVM}; taskset -pc "$((F + k - 1))" "$tid" >/dev/null ;;
    *) taskset -pc "$REST" "$tid" >/dev/null ;;
  esac
done
echo "pinned: vCPU0 -> host cpu$RT (nice -20), vCPU1-$((N - 1)) -> host $REST, other QEMU threads -> $REST"
IN
