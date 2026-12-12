#!/bin/sh
# qnx-demo.sh - the measurement campaign, run INSIDE the QNX 8.0 guest (M4).
#
# Same method as scripts/linux-demo.sh: servo at 1 kHz, 500 us deadline,
# SCHED_FIFO 80, pinned to cpu0; DURATION seconds per scenario:
#   A  servo alone                                        (baseline)
#   B  servo + LLM generating, 3 threads fenced off cpu0  (runmask)
#   C  servo + LLM generating, 4 threads on every cpu     (priority only)
# In C one llama.cpp thread must share cpu0 with the servo, so only the QNX
# scheduler's priority rules keep the servo on time.
#
# usage (in the guest): sh qnx-demo.sh BIN_DIR MODEL.gguf [DURATION_S] [OUT_DIR]
set -u
BIN=${1:?dir with rt_servo, devllm, llmcat}
MODEL=${2:?model.gguf}
DUR=${3:-300}
OUT=${4:-/dev/shmem/qnx-run}
DEV=/dev/llm
mkdir -p "$OUT" 2>/dev/null   # /dev/shmem has no directories; paths still work there
# The image starts a devllm at boot; this script runs its own per scenario.
slay -f devllm 2>/dev/null; sleep 1

prompt() {
  case $(($1 % 5)) in
    0) echo "Explain in two sentences what a joint position servo does." ;;
    1) echo "List three checks before enabling a robot arm." ;;
    2) echo "Why is deterministic scheduling important for motion control?" ;;
    3) echo "Describe inverse kinematics for a two-link arm briefly." ;;
    4) echo "What does a deadline miss mean for a 1 kHz control loop?" ;;
  esac
}

start_llm() { # $1 = avoid-cpu, $2 = threads, $3 = tag
  "$BIN/devllm" --model "$MODEL" --path "$DEV" --threads "$2" --max-tokens 128 \
    --avoid-cpu "$1" --token-log "$OUT/$3_tokens.csv" > "$OUT/$3_devllm.log" 2>&1 &
  LLM_PID=$!
  i=0
  while [ ! -e "$DEV" ]; do
    i=$((i + 1)); [ $i -gt 120 ] && { echo "devllm did not start" >&2; cat "$OUT/$3_devllm.log" >&2; exit 1; }
    sleep 1
  done
}

load_loop() { # keep the model generating until killed
  n=0
  while :; do
    "$BIN/llmcat" -d "$DEV" "$(prompt $n)" >> "$OUT/$1_answers.txt" 2>/dev/null
    echo >> "$OUT/$1_answers.txt"
    n=$((n + 1))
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
  load_loop "$1" & LOAD_PID=$!
  sleep 2
  servo "$1"
  kill "$LOAD_PID" 2>/dev/null; wait "$LOAD_PID" 2>/dev/null
  kill -INT "$LLM_PID" 2>/dev/null; wait "$LLM_PID" 2>/dev/null
  i=0; while [ -e "$DEV" ] && [ $i -lt 10 ]; do sleep 1; i=$((i + 1)); done
}

{
  echo "target: $(uname -a)"
  pidin info | sed -n '1,2p'
  echo "model: $(basename "$MODEL")  duration: ${DUR}s per scenario  servo cpu: 0"
} | tee "$OUT/env.txt"

echo "== A: servo alone"; servo A_alone
echo "== B: servo + LLM fenced off cpu0 (3 threads)"; run_with_llm B_llm_fenced 0 3
echo "== C: servo + LLM on all cpus (4 threads, priority only)"; run_with_llm C_llm_unfenced -1 4
echo "results in $OUT"
