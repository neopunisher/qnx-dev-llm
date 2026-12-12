#!/bin/sh
# qnx-demo.sh - the measurement campaign, run INSIDE the QNX 8.0 guest (M4).
#
# Same method as scripts/linux-demo.sh: servo at 1 kHz, 500 us deadline,
# SCHED_FIFO 80, pinned to cpu0; DURATION seconds per scenario:
#   A  servo alone                                        (baseline)
#   B  servo + LLM generating, ncpu-1 threads fenced off cpu0 (llm cluster)
#   C  servo + LLM generating, ncpu threads on every cpu      (priority only)
# In C one llama.cpp thread must share cpu0 with the servo, so only the QNX
# scheduler's priority rules keep the servo on time. By default devllm serves
# 16 concurrent replies (continuous batching) and 16 llmcat loops keep it busy.
#
# usage (in the guest): sh qnx-demo.sh BIN_DIR MODEL.gguf [DURATION_S] [OUT_DIR]
# env: PARALLEL  concurrent replies in devllm (continuous batching, default 16;
#                1 reproduces the single-stream runs qnx-run1/qnx-run2)
#      CLIENTS   concurrent llmcat loops keeping it busy (default = PARALLEL)
#      THREADS_B / THREADS_C  llama.cpp threads (default ncpu-1 / ncpu)
#      LOAD_CLUSTER  cluster the client loops run in for B (default llm; "" = anywhere)
#      SCENARIOS  which cases to run (default "A B C")
set -u
# Internal: one client loop keeping /dev/llm busy (started below inside the llm
# cluster with `on -c`, so the clients stay off the servo's CPU too).
if [ "${1:-}" = --load ]; then
  BIN=$2; DEV=$3; ANS=$4; n=$5
  while :; do
    case $((n % 5)) in
      0) p="Explain in two sentences what a joint position servo does." ;;
      1) p="List three checks before enabling a robot arm." ;;
      2) p="Why is deterministic scheduling important for motion control?" ;;
      3) p="Describe inverse kinematics for a two-link arm briefly." ;;
      4) p="What does a deadline miss mean for a 1 kHz control loop?" ;;
    esac
    "$BIN/llmcat" -d "$DEV" "$p" >> "$ANS" 2>/dev/null; echo >> "$ANS"
    n=$((n + 1))
  done
fi
BIN=${1:?dir with rt_servo, devllm, llmcat}
MODEL=${2:?model.gguf}
DUR=${3:-300}
OUT=${4:-/dev/shmem/qnx-run}
DEV=/dev/llm
NCPU=$(pidin info | grep -c '^Processor')
PARALLEL=${PARALLEL:-16}
CLIENTS=${CLIENTS:-$PARALLEL}
THREADS_B=${THREADS_B:-$((NCPU - 1))}
THREADS_C=${THREADS_C:-$NCPU}
LOAD_CLUSTER=${LOAD_CLUSTER-llm}
SELF=$(cd "$(dirname "$0")" && pwd)/$(basename "$0")
mkdir -p "$OUT" 2>/dev/null   # /dev/shmem has no directories; paths still work there
# The image starts a devllm at boot; this script runs its own per scenario.
slay -f devllm 2>/dev/null; sleep 1

start_llm() { # $1 = avoid-cpu, $2 = threads, $3 = tag
  "$BIN/devllm" --model "$MODEL" --path "$DEV" --threads "$2" --max-tokens 128 \
    --parallel "$PARALLEL" --avoid-cpu "$1" --token-log "$OUT/$3_tokens.csv" > "$OUT/$3_devllm.log" 2>&1 &
  LLM_PID=$!
  i=0
  while [ ! -e "$DEV" ]; do
    i=$((i + 1)); [ $i -gt 120 ] && { echo "devllm did not start" >&2; cat "$OUT/$3_devllm.log" >&2; exit 1; }
    sleep 1
  done
}

servo() { # $1 = tag
  "$BIN/rt_servo" --period-us 1000 --deadline-us 500 --duration-s "$DUR" --prio 80 --cpu 0 \
    --label "$1" --log "$OUT/$1_cycles.csv" --hist "$OUT/$1_hist.csv" --quiet \
    > "$OUT/$1_summary.txt" 2> "$OUT/$1_servo.log"
  cat "$OUT/$1_summary.txt"
}

run_with_llm() { # $1 = tag, $2 = avoid-cpu, $3 = threads
  start_llm "$2" "$3" "$1"
  LOAD_PIDS=""; c=0
  # B fences the clients too (they fork llmcat several times a second);
  # C runs everything everywhere.
  cl=""; [ "$2" -ge 0 ] && [ -n "$LOAD_CLUSTER" ] && cl="-c $LOAD_CLUSTER"
  while [ $c -lt "$CLIENTS" ]; do
    on $cl sh "$SELF" --load "$BIN" "$DEV" "$OUT/$1_answers.txt" $c & LOAD_PIDS="$LOAD_PIDS $!"; c=$((c + 1))
  done
  sleep 2
  servo "$1"
  kill $LOAD_PIDS 2>/dev/null; slay -f llmcat 2>/dev/null; wait $LOAD_PIDS 2>/dev/null
  kill -INT "$LLM_PID" 2>/dev/null; wait "$LLM_PID" 2>/dev/null
  i=0; while [ -e "$DEV" ] && [ $i -lt 10 ]; do sleep 1; i=$((i + 1)); done
}

{
  echo "target: $(uname -a)"
  pidin info | sed -n '1,2p'
  echo "model: $(basename "$MODEL")  duration: ${DUR}s per scenario  servo cpu: 0  cpus: $NCPU  parallel: $PARALLEL  clients: $CLIENTS  threads B/C: $THREADS_B/$THREADS_C"
} | tee "$OUT/env.txt"

for sc in ${SCENARIOS:-A B C}; do case $sc in
  A) echo "== A: servo alone"; servo A_alone ;;
  B) echo "== B: servo + LLM fenced off cpu0 ($THREADS_B threads)"; run_with_llm B_llm_fenced 0 "$THREADS_B" ;;
  C) echo "== C: servo + LLM on all cpus ($THREADS_C threads, priority only)"; run_with_llm C_llm_unfenced -1 "$THREADS_C" ;;
esac; done
echo "results in $OUT"
