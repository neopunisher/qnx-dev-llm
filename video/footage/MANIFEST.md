# Footage manifest

Everything in this folder was recorded on **Dec 10, 2026 from the Linux stand-in**. None of it is QNX footage.
Every frame carries an orange "LINUX STAND-IN – NOT QNX" banner, and every file name starts with `linux-standin_`.
Under the contest rules the hero shots of the entry video must come from the QNX 8.0 guest
(see `video/SCRIPT.md`). These clips are for rough cuts, timing and, at most, a short labelled
"how we measure" segment.

The media files (`*.mp4`, `*.mov`, `*.webm`, `*.cast`) are gitignored. This manifest and the tools in
`video/tools/` are committed, so every clip can be regenerated.

| File | Length | Resolution | What it shows |
|---|---:|---|---|
| `linux-standin_devllm-exchange.mp4` (+ `.cast`) | 29.9 s | 1920x1080, 30 fps, H.264 | `uname -sr` (Linux), `test_core` passing, `llmcat -t` asking qwen2.5-0.5b a question with time-to-first-byte, a prompt piped from stdin, then `llmcat </dev/null` replaying the latest reply (the Linux equivalent of `cat /dev/llm`) |
| `linux-standin_servo-A-vs-C.mp4` (+ `.cast`) | 34.6 s | 1920x1080, 30 fps, H.264 | `rt_servo` live status lines: 8 s alone (case A), then 10 s while devllm generates on every core (case C). Shows `SCHED_OTHER (FIFO denied)` and the misses it causes |
| `linux-standin_rtstat-report.mp4` (+ `.cast`) | 19.2 s | 1920x1080, 30 fps, H.264 | `rtstat report` on `results/linux-run2` case C (LLM-generating vs idle windows), then `rtstat table` for A/B/C |
| `linux-standin_rtstat-timelines-ABC.mp4` | 19.5 s | 1920x1080, 30 fps, H.264 | The three committed SVG timelines from `results/linux-run2` (A, B, C) revealed left to right, with the miss count in each title |

## How they were made

No screen recorder was used. A small recorder runs scripted demo steps in a real pseudo-terminal and writes an
asciinema v2 `.cast` (real program output with real timing; typing is simulated at 28 chars/s; output gaps over
2.5–3 s are shortened, which only affects model start-up). A renderer then draws each frame with `pyte` + Pillow and
pipes it to ffmpeg.

- `video/tools/termcast.py`: scripted pty recorder (stdlib only, runs on the dev host and the Mac).
- `video/tools/scene_devllm.json`, `scene_servo.json`, `scene_rtstat.json`: the steps for each clip.
- `video/tools/render_cast.py`: `.cast` to 1080p MP4 with the banner and a caption (uv script; needs ffmpeg).
- `video/tools/render_charts.py`: SVG timelines to an animated 1080p MP4 (uv script; needs rsvg-convert, ffmpeg).

Recording conditions on the dev host (shared host, so everything ran under `nice`): the recorder ran at `nice -n 5`,
devllm and the `llmcat` load loop at `nice -n 15`, devllm with 6 threads and qwen2.5-0.5b-instruct q4_k_m. The servo was
unprivileged, so it ran `SCHED_OTHER`. These are demonstration clips, not the measurement run; the measured numbers
are in `results/README.md` (linux-run2).

## Regenerate

```sh
# 1. record the two live clips on the dev host (binaries from ~/hackathons/qnx/proj/build)
scp video/tools/termcast.py video/tools/scene_devllm.json video/tools/scene_servo.json <host>:hackathons/qnx/video/
ssh <host> 'cd ~/hackathons/qnx/video && export DEVLLM=/tmp/ct-video.sock PATH=$HOME/hackathons/qnx/proj/build:$PATH &&
  for s in devllm servo; do rm -f $DEVLLM; nice -n 5 python3 termcast.py scene_$s.json $s.cast --cwd ~/hackathons/qnx/proj; done; rm -f $DEVLLM'
scp <host>:hackathons/qnx/video/devllm.cast video/footage/linux-standin_devllm-exchange.cast
scp <host>:hackathons/qnx/video/servo.cast  video/footage/linux-standin_servo-A-vs-C.cast

# 2. record the rtstat clip on the Mac (needs the local results/linux-run2/*_cycles.csv)
(cd tools/rtstat && cargo build --release)
PATH=$PWD/tools/rtstat/target/release:$PATH python3 video/tools/termcast.py \
  video/tools/scene_rtstat.json video/footage/linux-standin_rtstat-report.cast --cols 150

# 3. render (Mac: uses Menlo/Helvetica Neue from /System/Library/Fonts)
uv run video/tools/render_cast.py video/footage/linux-standin_devllm-exchange.cast video/footage/linux-standin_devllm-exchange.mp4 --cols 110 \
  --caption "Recorded Dec 10, 2026 on Ubuntu x86_64 (dev host). /dev/llm protocol over the Linux unix-socket front end. Not QNX."
uv run video/tools/render_cast.py video/footage/linux-standin_servo-A-vs-C.cast video/footage/linux-standin_servo-A-vs-C.mp4 --cols 148 \
  --caption "Recorded Dec 10, 2026 on Ubuntu x86_64 (dev host). SCHED_OTHER (FIFO refused, unprivileged). Not QNX."
uv run video/tools/render_cast.py video/footage/linux-standin_rtstat-report.cast video/footage/linux-standin_rtstat-report.mp4 --cols 150 \
  --caption "rtstat on the Mac over results/linux-run2 (Linux stand-in, Dec 10, 2026). Not QNX."
R=results/linux-run2
uv run video/tools/render_charts.py video/footage/linux-standin_rtstat-timelines-ABC.mp4 \
  "A: servo alone (546 misses / 59,914 cycles)=$R/A_alone.svg" \
  "B: + LLM fenced off the servo core (1,685 misses)=$R/B_llm_fenced.svg" \
  "C: + LLM on every core (2,190 misses)=$R/C_llm_unfenced.svg"
```

## Reusing the tools for the QNX footage

The same recorder works against the QNX guest, because each step is just a shell command. Wrap guest commands in
`ssh -p 2222 root@127.0.0.1 '...'`, set `--prompt 'qnx-llm# '`, and render with
`render_cast.py --qnx --banner "QNX 8.0 GUEST (QEMU/KVM)" --banner-sub "..." --caption "..."` (the stand-in banner is the default and cannot be dropped by accident). For the
submission, a real screen recording of the guest console (with `uname -a` visible) is still the most convincing
evidence; see `video/SCRIPT.md`.
