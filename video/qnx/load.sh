#!/bin/sh
# load.sh - keep /dev/llm busy for the video: N client loops (default 16).
# usage (in the QNX guest): sh load.sh start [N] [CLUSTER] | sh load.sh stop
# With CLUSTER (e.g. llm) the clients run inside that QNX scheduling cluster.
STOP=/dev/shmem/load.stop
case "${1:-start}" in
  start)
    rm -f $STOP; n=${2:-16}; cl=""; [ -n "${3:-}" ] && cl="-c $3"; i=0
    while [ $i -lt $n ]; do
      nohup on $cl sh -c "while [ ! -e $STOP ]; do /system/bin/llmcat 'Describe inverse kinematics for a two-link arm briefly.' >/dev/null 2>&1; done" </dev/null >/dev/null 2>&1 &
      i=$((i + 1))
    done ;;
  status) ;;
  stop)
    touch $STOP; slay -f llmcat >/dev/null 2>&1; sleep 2; rm -f $STOP ;;
esac
# status: how many clients are running and the latest finished replies
[ "${1:-}" = status ] && { echo "llmcat clients running: $(pidin -f n | grep -c llmcat)"; tail -n 3 /dev/shmem/devllm.log; }
