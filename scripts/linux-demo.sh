#!/usr/bin/env bash
# linux-demo.sh - run the measurement method on Linux (the stand-in platform).
#
# Three scenarios, each DURATION seconds, servo at 1 kHz with a 500 us deadline:
#   A  servo alone                              (baseline)
#   B  servo + LLM generating, LLM fenced off the servo core
#   C  servo + LLM generating, LLM allowed on every core including the servo core
#
# The servo asks for SCHED_FIFO; without CAP_SYS_NICE / rtprio it falls back to
# SCHED_OTHER and says so in every log. These are Linux numbers, not QNX numbers.
#
# usage: scripts/linux-demo.sh BUILD_DIR MODEL.gguf [DURATION_S] [OUT_DIR]
set -euo pipefail

BUILD=${1:?build dir}
MODEL=${2:?model.gguf}
DUR=${3:-30}
OUT=${4:-results/linux-$(date +%Y%m%d-%H%M%S)}
NCPU=$(nproc)
SERVO_CPU=${SERVO_CPU:-$((NCPU - 1))}   # the core reserved for the servo
SOCK=$(mktemp -u /tmp/devllm.XXXXXX.sock)
mkdir -p "$OUT"

PROMPTS=(
  "Explain in two sentences what a joint position servo does."
  "List three checks before enabling a robot arm."
  "Why is deterministic scheduling important for motion control?"
  "Describe inverse kinematics for a two-link arm briefly."
  "What does a deadline miss mean for a 1 kHz control loop?"
)

start_llm() { # $1 = avoid-cpu (-1 = no fence), $2 = tag
  nice -n 10 "$BUILD/devllm" --model "$MODEL" --path "$SOCK" --threads $((NCPU - 1)) \
    --max-tokens 128 --avoid-cpu "$1" --token-log "$OUT/$2_tokens.csv" > "$OUT/$2_devllm.log" 2>&1 &
  LLM_PID=$!
  for _ in $(seq 1 120); do [ -S "$SOCK" ] && return 0; sleep 0.5; done
  echo "devllm did not start" >&2; cat "$OUT/$2_devllm.log" >&2; exit 1
}

load_loop() { # keep the model generating until killed
  local i=0
  while :; do
    nice -n 10 "$BUILD/llmcat" -d "$SOCK" "${PROMPTS[$((i % ${#PROMPTS[@]}))]}" >> "$OUT/$1_answers.txt" 2>/dev/null || true
    i=$((i + 1))
  done
}

servo() { # $1 = tag
  "$BUILD/rt_servo" --period-us 1000 --deadline-us 500 --duration-s "$DUR" --prio 80 --cpu "$SERVO_CPU" \
    --label "$1" --log "$OUT/$1_cycles.csv" --hist "$OUT/$1_hist.csv" --quiet \
    > "$OUT/$1_summary.txt" 2> "$OUT/$1_servo.log" || true
  cat "$OUT/$1_summary.txt"
}

run_with_llm() { # $1 = tag, $2 = avoid-cpu
  start_llm "$2" "$1"
  load_loop "$1" & LOAD_PID=$!
  sleep 2 # let generation get going
  servo "$1"
  kill "$LOAD_PID" 2>/dev/null || true; wait "$LOAD_PID" 2>/dev/null || true
  kill -INT "$LLM_PID" 2>/dev/null || true; wait "$LLM_PID" 2>/dev/null || true
  rm -f "$SOCK"
}

{
  echo "host: $(uname -srm), $(nproc) cpus, $(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2- | xargs)"
  echo "load before run: $(cut -d' ' -f1-3 /proc/loadavg)"
  echo "model: $(basename "$MODEL")  duration: ${DUR}s per scenario  servo cpu: $SERVO_CPU"
} | tee "$OUT/env.txt"

echo "== A: servo alone"; servo A_alone
echo "== B: servo + LLM fenced off cpu$SERVO_CPU"; run_with_llm B_llm_fenced "$SERVO_CPU"
echo "== C: servo + LLM on all cpus"; run_with_llm C_llm_unfenced -1
echo "results in $OUT"
