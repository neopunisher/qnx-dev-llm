# Running the demo

Build first (`docs/INSTALL.md`). Commands below show the QNX guest (`qnx#`) and the Linux stand-in (`linux$`).
The programs and flags are the same on both; only the `/dev/llm` path differs.

**Status, Dec 12, 2026:** every `linux$` command (Dec 10) and every `qnx#` command (Dec 12, QNX 8.0 guest under QEMU/KVM) here has been run. QNX results: `results/qnx-run2/README.md`.

## The programs

| Program | What it does | Key flags |
|---|---|---|
| `devllm` | Serves the model as a file. QNX: resource manager at `/dev/llm`. Linux: unix socket (default `/tmp/devllm.sock`) | `--model FILE`, `--fake`, `--threads N` (default cpus−1), `--avoid-cpu N` (keep all LLM threads off CPU N; `-1` = no fence; default 0), `--max-tokens N` (128), `--ctx N` (2048), `--temp T` (0 = greedy), `--system TEXT`, `--token-log FILE`, `--path P`, `--verbose` |
| `llmcat` | Client: open, write prompt, read until EOF. Prompt from argv, else stdin. No prompt = read-only open (replays the latest reply) | `-d PATH` (or `$DEVLLM`), `-t` (time to first byte, bytes, seconds on stderr) |
| `rt_servo` | 1 kHz two-link arm servo with per-cycle deadline accounting and a status line every second | `--period-us` (1000), `--deadline-us` (500), `--duration-s` (30), `--prio` (80; 0 = don't ask), `--cpu` (0; −1 = don't pin), `--tick-us` (QNX only: `ClockPeriod`), `--spin-us` (extra work per cycle), `--log FILE`, `--hist FILE`, `--label`, `--quiet` |
| `test_core` | Unit tests: `/dev/llm` protocol with the fake generator, latency statistics, arm model | none |
| `rtstat` (host) | Analyzer: `report` (one run, optional token log and SVG) and `table` (markdown comparison) | `report --cycles F [--tokens F] [--svg F] [--title T]`, `table F...` |

## 1. Talk to the model

QNX guest:

```sh
qnx# on -p 10 /data/devllm --model /data/model.gguf --avoid-cpu 0 --token-log /data/tokens.csv > /data/devllm.log 2>&1 &
qnx# waitfor /dev/llm 60
qnx# ls -l /dev/llm ; pidin -p devllm
qnx# echo "Is joint 2 tracking?" > /dev/llm ; cat /dev/llm
qnx# /data/llmcat -t "List three checks before enabling the arm"
```

Linux stand-in:

```sh
linux$ export DEVLLM=/tmp/devllm-$USER.sock PATH=$PWD/build:$PATH
linux$ nice -n 15 devllm --model qwen2.5-0.5b-instruct-q4_k_m.gguf --path $DEVLLM --threads 6 --avoid-cpu 11 &
linux$ llmcat -t "In one sentence, why must a robot arm servo loop never miss its deadline?"
linux$ echo "Is joint 2 tracking its setpoint?" | llmcat
linux$ llmcat </dev/null          # read-only open: replays the latest reply, like `cat /dev/llm`
```

Protocol in one paragraph: one `open()` is one exchange. Writes add to the prompt; the first read submits it and further
reads stream tokens, returning 0 at the end. A write-only open submits on `close()` and becomes the "latest" job; a
read-only open streams the latest job from the start. That is why `echo > /dev/llm; cat /dev/llm` works. Details in
`docs/ARCHITECTURE.md`.

## 2. Watch the servo

```sh
qnx#   /data/rt_servo --cpu 0 --prio 80 --duration-s 60
linux$ rt_servo --cpu 11 --duration-s 10
```

Status line, once a second (values are per interval except the counters):

```
[rt_servo] t=  3.0s cycles=2995    misses=33   max_wake= 2282.2us max_resp= 2282.7us track_err=0.73mm
```

At the end it prints a summary with min/mean/p50/p99/p99.9/max for wake latency and response time, misses, skipped
releases and the worst arm tracking error.

## 3. The three scenarios

Each scenario runs the same servo (1 kHz, 500 µs deadline, pinned to the control core) for the same duration:

| | Servo | LLM | What it tests |
|---|---|---|---|
| **A** | alone | idle | baseline: timer, scheduler and (on QEMU) host noise |
| **B** | + LLM | generating nonstop, fenced off the servo core (`--avoid-cpu <servo cpu>`) | partitioning by CPU |
| **C** | + LLM | generating nonstop on **every** core (`--avoid-cpu -1`) | priority alone protecting the loop |

The claim to prove on QNX: **B and C add zero misses compared with A.**

### Linux stand-in, one command

```sh
linux$ nice scripts/linux-demo.sh build /path/model.gguf 60 results/linux-$(date +%Y%m%d)
```

It starts `devllm` at `nice 10`, keeps it busy with an `llmcat` loop over five prompts, and runs `rt_servo --quiet` for
each scenario, writing `*_cycles.csv`, `*_hist.csv`, `*_summary.txt`, `*_servo.log`, `*_tokens.csv`, `*_devllm.log`
and `*_answers.txt` into the output directory. The servo core defaults to the last CPU (`SERVO_CPU=` to change).

### QNX measurement (5 minutes each)

```sh
qnx# slay devllm 2>/dev/null
qnx# /data/rt_servo --cpu 0 --prio 80 --duration-s 300 --label A --log /data/A_cycles.csv --hist /data/A_hist.csv
qnx# on -p 10 /data/devllm --model /data/model.gguf --avoid-cpu 0 --token-log /data/tokens_B.csv > /data/devllm_B.log 2>&1 &
qnx# waitfor /dev/llm 60
qnx# (while true; do /data/llmcat "Describe inverse kinematics briefly." >/dev/null; done) & LOAD=$!
qnx# /data/rt_servo --cpu 0 --prio 80 --duration-s 300 --label B --log /data/B_cycles.csv --hist /data/B_hist.csv
qnx# kill $LOAD ; slay devllm
qnx# on -p 10 /data/devllm --model /data/model.gguf --avoid-cpu -1 --token-log /data/tokens_C.csv > /data/devllm_C.log 2>&1 &
qnx# waitfor /dev/llm 60
qnx# (while true; do /data/llmcat "Describe inverse kinematics briefly." >/dev/null; done) & LOAD=$!
qnx# /data/rt_servo --cpu 0 --prio 80 --duration-s 300 --label C --log /data/C_cycles.csv --hist /data/C_hist.csv
qnx# kill $LOAD ; slay devllm
```

On the host:

```sh
mkdir -p results/qnx-run1
scp -P 2222 'root@127.0.0.1:/data/*.csv' 'root@127.0.0.1:/data/*.log' results/qnx-run1/
ssh -p 2222 root@127.0.0.1 'uname -a; pidin info' > results/qnx-run1/env.txt    # record what the guest was
for c in A B C; do
  tok=; [ $c != A ] && tok="--tokens results/qnx-run1/tokens_$c.csv"
  tools/rtstat/target/release/rtstat report --cycles results/qnx-run1/${c}_cycles.csv $tok \
    --svg results/qnx-run1/$c.svg --title "QNX 8.0 guest: case $c"
done | tee results/qnx-run1/rtstat-report.txt
tools/rtstat/target/release/rtstat table results/qnx-run1/*_cycles.csv | tee results/qnx-run1/table.md
```

For cleaner guest numbers, pin the container's vCPU threads to host cores nobody else is using
(`docker run --cpuset-cpus`, see PLAN.md risk R4) and say in the write-up that it is a KVM guest on a shared host.
If wake latencies cluster at the system tick, try `rt_servo --tick-us 100`, and report that you did.

## 4. Reading the results

- **cycle**: one release of the 1 kHz loop. Release times are ideal (`first + k × period`), not "when we last woke up",
  so drift and overruns can't hide.
- **wake latency** = start − release. **response** = finish − release.
- **miss**: response > deadline (500 µs). **skipped releases**: whole periods the loop never ran because it was late; each
  one also counts as a miss.
- **p50 / p99 / p99.9 / max**: percentiles from the histogram (`--hist`), in µs. For a real-time claim, look at max and
  misses, not the mean.
- **track err**: worst position error of the simulated arm after a 0.5 s settling period. Late cycles feed into the
  plant model, so misses show up here as millimetres.
- **LLM generating / LLM idle** (rtstat with `--tokens`): the cycles split by whether the model was producing tokens at
  that moment, from `devllm --token-log` (same monotonic clock). If the model was busy ~100% of the run, the idle row is tiny.
- **sched** in the table: what the servo actually got. On Linux unprivileged it reads
  `SCHED_OTHER (FIFO denied: Operation not permitted)`; on QNX it should read `SCHED_FIFO/80` with the runmask CPU.
  If it doesn't, the run isn't the real-time configuration.
- **SVG timelines**: x = time, y = wake latency on a log scale. Light blue = min–max per pixel column, dark blue = median,
  red dashed line = deadline, red ticks along the top = columns that contain a miss, shaded background = LLM generating.

How to read A vs B vs C: misses in A come from the platform itself (on QEMU, mostly the host stealing time from the
vCPU). The LLM's effect is B − A and C − A. On QNX the goal is that both are zero.

### Linux baseline (results/linux-run2, 60 s each, NOT QNX)

| scenario | cycles | misses | wake max |
|---|---:|---:|---:|
| A servo alone | 59,914 | 546 | 3,483 µs |
| B + LLM fenced | 59,835 | 1,685 | 6,784 µs |
| C + LLM on all cores | 59,677 | 2,190 | 10,127 µs |

`SCHED_OTHER`, unprivileged, shared host. See `results/README.md` for what this does and does not show.

## 5. Demo footage

Linux stand-in clips (clearly bannered "LINUX STAND-IN – NOT QNX") and the tools that made them are in `video/`;
see `video/footage/MANIFEST.md`. The shot list for the entry video, with the exact QNX commands to capture, is
`video/SCRIPT.md`.
