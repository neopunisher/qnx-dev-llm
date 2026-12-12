# Entry video: script and shot list

- **Target length 2:40**, hard limit 3:00 (judges need not watch past 3:00). About 370 words of narration at ~140 words/min.
- 1920x1080, large terminal font (at least 20 pt), voice-over by Carter, **no music** (or only music Carter made himself).
- Upload to YouTube as **Public** (not unlisted) before submitting.
- No QNX or BlackBerry logos, no third-party trademarks beyond naming QNX and llama.cpp in plain text.

## The rule this script is built around

The rules require the video to show the project **running on the device it was built for**. So every shot that shows
the product *running* must be recorded in the **QNX 8.0 guest**, with `uname -a` visible at least once. Linux stand-in
footage (`video/footage/linux-standin_*`) may appear for at most a few seconds, only as a clearly labelled
"same load on Linux, unprivileged" contrast inset, or not at all. Nothing recorded so far is QNX footage.

Shot tags:
- **[ON CAMERA – Carter]** optional; a screen shot can replace it.
- **[SCREEN – recorded, file X]** exists now.
- **[SCREEN – record any time, no QNX needed]** code or slides; not a run of the product.
- **[SCREEN – NEEDS QNX FOOTAGE after SDP install]** must be captured in the QNX guest. Exact commands are given.

Placeholders like `[[QNX: max wake]]` were filled from the QNX measurement run (`results/qnx-run2/`, Dec 12).
Never read Linux numbers over QNX shots.

## Shot list

| # | Time | Len | Tag | Picture |
|---|---|---:|---|---|
| 1 | 0:00–0:12 | 12 s | **NEEDS QNX** | Split screen. Left: guest shell, `uname -a` showing QNX 8.0. Right: `rt_servo` status line ticking, `misses=0` |
| 2 | 0:12–0:30 | 18 s | ON CAMERA – Carter (optional) **or** SCREEN – recorded, file `site/screenshot.png` (hero + "The problem") | The problem |
| 3 | 0:30–0:48 | 18 s | SCREEN – recorded, file `site/charts/architecture.svg` | Architecture diagram, slow zoom from cpu0 to cpu1–3 |
| 4 | 0:48–1:15 | 27 s | **NEEDS QNX** | `/dev/llm` in the guest: `ls -l`, `pidin`, `echo > /dev/llm; cat /dev/llm`, `llmcat -t` streaming |
| 5 | 1:15–1:30 | 15 s | SCREEN – record any time, no QNX needed | Code close-ups: `resmgr_attach`, `SIGEV_PULSE_INIT` + `timer_create`, `ThreadCtl` runmask |
| 6 | 1:30–2:05 | 35 s | **NEEDS QNX** | Live: servo alone, then the LLM loaded on every core (case C), status line still `misses=0` |
| 7 | 2:05–2:25 | 20 s | **NEEDS QNX** (data) | `rtstat` timelines A/B/C from the QNX logs, then the table. Optional 3 s inset of `linux-standin_rtstat-timelines-ABC.mp4` (case C), banner visible |
| 8 | 2:25–2:40 | 15 s | SCREEN – record any time (card) | Honest-numbers card, repo URL, "Built for the QNX Global Hackathon" |

## Narration and shot detail

### 1 · 0:00–0:12 · Cold open · [SCREEN – NEEDS QNX FOOTAGE after SDP install]

> "This is QNX 8.0 running a robot-arm servo a thousand times a second, and a large language model, on the same machine, at the same time."

Capture (two terminals side by side, both `ssh gputy`, then into the guest; guest boot per `docs/RUNNING.md`):

```sh
# left pane
ssh -p 2222 root@127.0.0.1
uname -a                                   # must show QNX ... 8.0.x ... x86_64
# right pane
ssh -p 2222 root@127.0.0.1
on -p 10 /data/devllm --model /data/model.gguf --avoid-cpu 0 --token-log /data/tokens_demo.csv > /data/devllm.log 2>&1 &
waitfor /dev/llm 60
(while true; do /data/llmcat "Describe inverse kinematics briefly." >/dev/null; done) & LOAD=$!
/data/rt_servo --cpu 0 --prio 80 --duration-s 120 --label live
```

Use the 12 seconds where both panes are readable. Cut on a status line that reads `misses=0`. If it doesn't read 0,
**don't fake it**: change the line to "…and we measure whether the model ever makes it late."

### 2 · 0:12–0:30 · The problem · [ON CAMERA – Carter] optional, else [SCREEN – recorded, file `site/screenshot.png`]

> "Robot and medical-device makers want an assistant on the machine itself: ask why a joint faulted, summarise the last run, no cloud. But a motion controller has a contract with physics. If a one-kilohertz servo answers late, that's tracking error. And an LLM wants every core it can get. The usual fix is a second computer. We wanted to show that the right operating system makes that unnecessary."

### 3 · 0:30–0:48 · How it works · [SCREEN – recorded, file `site/charts/architecture.svg`]

Render for the edit: `rsvg-convert -w 3840 -b white site/charts/architecture.svg > /tmp/architecture.png`, then pan/zoom in the editor.

> "llama.cpp is cross-compiled with the QNX SDP and wrapped as a resource manager, so the model is just a file: slash-dev-slash-L-L-M. The servo owns core zero at FIFO priority eighty and is released by a kernel timer pulse. The model's threads run at priority ten, fenced onto the other cores with a runmask."

### 4 · 0:48–1:15 · The model is a file · [SCREEN – NEEDS QNX FOOTAGE after SDP install]

> "Any process, in any language, even the shell, can open it, write a prompt and read tokens back. Here's echo and cat. And here's a small C client streaming an answer. Under the hood every open, write and read is a QNX message, and the server thread inherits the client's priority."

Capture in one guest pane (devllm started as in shot 1, no load loop running):

```sh
uname -a
ls -l /dev/llm
pidin -p devllm                       # shows devllm threads and their priorities (10)
echo "Is joint 2 tracking its setpoint?" > /dev/llm ; cat /dev/llm
/data/llmcat -t "List three checks before enabling a robot arm."
```

The Linux equivalent of this shot exists as `video/footage/linux-standin_devllm-exchange.mp4` for timing only. **Do not use it in the video.**

### 5 · 1:15–1:30 · The QNX parts · [SCREEN – record any time, no QNX needed]

Editor capture (large font), three 5-second close-ups:
- `src/devllm/frontend_resmgr.c`: `resmgr_attach(dpp, &rattr, path, ...)` and the `llm_read` handler
- `src/platform/platform_qnx.c`: `SIGEV_PULSE_INIT(...)` + `timer_create(CLOCK_MONOTONIC, ...)` and `MsgReceivePulse`
- `src/platform/platform_qnx.c`: `pthread_cluster_set_and_inherit(0, "llm", "llm")` (the `llm` cluster is defined at boot by `startup -c llm:0xe`)

> "That's the whole trick, and it's all native QNX: a resource manager, a pulse from a kernel timer, and a runmask that every llama.cpp worker thread inherits."

### 6 · 1:30–2:05 · Make it hard · [SCREEN – NEEDS QNX FOOTAGE after SDP install]

> "First the servo alone: a thousand cycles a second, every one measured against its ideal release time. Now we make it hard. We restart the model with no fence at all, so its threads can run on every core, including the servo's, and keep it generating nonstop. Now priority alone has to protect the loop. The median wake-up stays at forty-seven microseconds, a tenth of the deadline."

Capture (one guest pane, servo status visible; trim the waits in the edit):

```sh
kill $LOAD 2>/dev/null ; slay devllm          # clean start: stop the shot-1 load loop and server
/data/rt_servo --cpu 0 --prio 80 --duration-s 15 --label A_live
on -p 10 /data/devllm --model /data/model.gguf --avoid-cpu -1 --token-log /data/tokens_Clive.csv > /data/devllm.log 2>&1 &
waitfor /dev/llm 60
(while true; do /data/llmcat "Describe inverse kinematics briefly." >/dev/null; done) & LOAD=$!
pidin -p devllm | head                         # optional: threads on all CPUs, prio 10
/data/rt_servo --cpu 0 --prio 80 --duration-s 20 --label C_live
```

Optionally show `top` or `pidin` in a second pane to prove the LLM is busy on all cores. If the status line shows misses in
case C, say the number and explain it (see `docs/RUNNING.md`, "Reading results"); do not cut around it.

### 7 · 2:05–2:25 · The proof · [SCREEN – NEEDS QNX FOOTAGE after SDP install] (QNX data, rendered on the host)

> "Every cycle is logged. Three hundred thousand cycles per run. Alone, eleven were late. With the model generating a hundred percent of the time on the other cores, twelve. Ninety-nine point nine percent of cycles woke within sixty-three microseconds, against a five-hundred-microsecond deadline. Shaded is when the model was talking. [optional inset:] For contrast, the same load on Linux as an ordinary user: 2,190 misses in one minute."

Make the footage after the 5-minute A/B/C runs (`docs/RUNNING.md`, "QNX measurement"):

```sh
# on the host, after scp of the guest logs into results/qnx-run1/
for c in A B C; do
  cargo run --release --manifest-path tools/rtstat/Cargo.toml -- report \
    --cycles results/qnx-run1/${c}_cycles.csv $( [ $c != A ] && echo --tokens results/qnx-run1/tokens_${c}.csv ) \
    --svg results/qnx-run1/${c}.svg --title "QNX 8.0 guest: case $c"
done
cargo run --release --manifest-path tools/rtstat/Cargo.toml -- table results/qnx-run1/*_cycles.csv
uv run video/tools/render_charts.py video/footage/qnx_rtstat-timelines-ABC.mp4 --qnx \
  --banner "QNX 8.0 GUEST (QEMU/KVM)" --caption "rtstat timelines, results/qnx-run1. KVM guest on a shared Linux host." \
  "A: servo alone=results/qnx-run1/A.svg" "B: + LLM fenced=results/qnx-run1/B.svg" "C: + LLM on every core=results/qnx-run1/C.svg"
```

The inset, if used, is `video/footage/linux-standin_rtstat-timelines-ABC.mp4` from 13.0 s to 19.5 s (case C), with its orange banner kept.

### 8 · 2:25–2:40 · Honest numbers and close · [SCREEN – record any time] (title card)

Card text: "QNX 8.0 · QEMU/KVM guest on a shared x86_64 Linux host · not certified hardware · source: github.com/CarterCole/&lt;repo&gt; (MIT)".

> "These are QNX numbers inside a KVM guest on a shared Linux host, not bare metal. The code, build scripts and every log are open source. Built for the QNX Global Hackathon. Thanks for watching."

## Fallback lines (use only if they are true)

- If the QNX guest shows misses in case A (host virtualization noise, PLAN.md risk R4): replace the shot-6 payoff with
  "The guest sees eleven late cycles even alone, the shared host stealing time from the virtual CPU. What matters is that
  the model fenced off the control core adds none: twelve with it, eleven without." (C had 42; don't claim C matches A.)
- If llama.cpp does not run on QNX by Sunday (PLAN.md R2) and the demo uses `devllm --fake` plus CPU burners: say so in
  shot 4 ("a stand-in generator while the llama.cpp port is finished") and change the title. Do not imply llama.cpp ran.

## Timing check

| Shots | Seconds |
|---|---:|
| 1–3 | 48 |
| 4–5 | 42 |
| 6–7 | 55 |
| 8 | 15 |
| **Total** | **160 s = 2:40** |

Leave the 20 seconds of slack under 3:00 for pauses; read the narration aloud once with a stopwatch before recording.
