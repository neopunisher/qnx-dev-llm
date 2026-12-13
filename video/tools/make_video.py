# /// script
# requires-python = ">=3.11"
# dependencies = ["pyte", "pillow"]
# ///
"""make_video.py - assemble the entry video from real QNX terminal recordings,
generated cards, the run4 chart and a synthetic narration track.

usage: uv run video/tools/make_video.py [--piper PIPER_BIN --voice VOICE.onnx] [--out video/out]

Inputs (regenerate with video/tools/termcast.py, see video/SCRIPT.md "Producing the cut"):
  video/footage/qnx_{open,devllm,hard,results}.cast   recorded in the QNX 8.0 guest over ssh
  results/qnx-run4/jitter.png
Outputs: OUT/qnx-devllm-demo.mp4 (1920x1080, H.264 + AAC), OUT/qnx-devllm-demo.srt, OUT/build/* (intermediates).
Without --piper the video is built with captions only (silent).
"""
from __future__ import annotations

import argparse
import re
import subprocess
import wave
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
W, H, FPS = 1920, 1080, 30
BG, FG, DIM = (13, 17, 23), (230, 237, 243), (139, 148, 158)
BLUE, ORANGE, GREEN = (37, 125, 224), (244, 114, 48), (0, 184, 148)
QNX_BANNER = (11, 92, 173)
DEJAVU = "/usr/share/fonts/truetype/dejavu/"
SUB_BAND = 130          # px kept free above the footer for burned-in captions
LEAD, TAIL = 0.6, 0.7   # silence before / after each section's narration (s)


def font(size: int, bold: bool = False, mono: bool = False) -> ImageFont.FreeTypeFont:
    name = ("DejaVuSansMono" if mono else "DejaVuSans") + ("-Bold" if bold else "")
    return ImageFont.truetype(DEJAVU + name + ".ttf", size)


# Captions are what the viewer reads; "say" is what the TTS voice is given.
def say(text: str) -> str:
    for a, b in [("/dev/llm", "slash dev slash L L M"), ("QNX", "Q N X"), ("llama.cpp", "llama dot C P P"),
                 ("µs", " microseconds"), ("0x7e", "seven E"), ("tok/s", "tokens a second"),
                 ("KVM", "K V M"), ("SDP", "S D P"), ("FIFO", "fifo")]:
        text = text.replace(a, b)
    return text


SECTIONS = [
    dict(id="title", visual=[("card", "title", 3.5)], text=""),
    dict(id="open", visual=[("cast", "qnx_open", "QNX 8.0 GUEST · LIVE", "16 clients on /dev/llm · servo on cpu0")],
         text="This is QNX 8.0 running a robot-arm servo a thousand times a second, while a language model answers "
              "sixteen clients on the other cores of the same machine."),
    dict(id="problem", visual=[("card", "problem", 0)],
         text="Robot and medical-device makers want an assistant on the machine itself: ask why a joint faulted, "
              "summarise the last run, no cloud. But a motion controller has a contract with physics. If a "
              "one-kilohertz servo answers late, that's tracking error. And a language model wants every core it "
              "can get. The usual fix is a second computer. We wanted to show that the right operating system "
              "makes that unnecessary."),
    dict(id="arch", visual=[("card", "arch", 0)],
         text="llama.cpp is cross-compiled with the QNX SDP and wrapped as a resource manager, so the model is just "
              "a file: /dev/llm. The servo owns core zero at FIFO priority eighty and is released by a kernel timer "
              "pulse. The model runs at priority ten, fenced onto the other six cores by a scheduling cluster "
              "defined at boot."),
    dict(id="devllm", visual=[("cast", "qnx_devllm", "QNX 8.0 GUEST · LIVE", "the model is a file")],
         text="Any process, in any language, even the shell, can open it, write a prompt and read tokens back. "
              "The model's threads carry the cluster's runmask, 0x7e: CPUs one to six. Here's echo and cat, and a "
              "small C client streaming an answer. Every open, write and read is a QNX message, and the server "
              "inherits the client's priority."),
    dict(id="code", visual=[("card", "code1", 0), ("card", "code2", 0), ("card", "code3", 0)],
         text="That's the whole trick, and it's all native QNX: a resource manager, a pulse from a kernel timer, "
              "and a scheduling cluster that every llama.cpp worker thread inherits."),
    dict(id="hard", visual=[("cast", "qnx_hard", "QNX 8.0 GUEST · LIVE", "case A, then case C")],
         text="First the servo alone: a thousand cycles a second, each measured against its ideal release time. "
              "Now we make it hard. We restart the model with no fence at all, so its threads can run on every "
              "core, including the servo's, with sixteen clients keeping it busy. Now priority alone protects the "
              "loop. The median wake-up stays under fifty microseconds, but even this ten-second take had one late "
              "cycle. That tail is why we fence the model off the control core."),
    dict(id="proof", visual=[("card", "chart", 0), ("cast", "qnx_results", "QNX 8.0 RESULTS · ANALYSED ON THE HOST",
                                                    "results/qnx-run4 · 300 s per case")],
         text="Every cycle is logged: three hundred thousand per run. Alone, zero were late. With the model "
              "answering sixteen clients at once on the other cores, a hundred and sixty-nine tokens a second in "
              "total, five were late, and ninety-nine point nine percent of cycles woke within eighty-four "
              "microseconds, against a five-hundred-microsecond deadline. Let the model onto the servo's core and "
              "it's forty-nine: that's why the fence matters. One client alone gets about sixty tokens a second; "
              "the total comes from batching."),
    dict(id="close", visual=[("card", "close", 0)],
         text="These are QNX numbers inside a KVM guest on a shared Linux host, not bare metal. The code, build "
              "scripts and every log are open source. Built for the QNX Global Hackathon. Thanks for watching."),
]


# ---------- cards ----------------------------------------------------------

def canvas(title: str | None = None) -> tuple[Image.Image, ImageDraw.ImageDraw]:
    img = Image.new("RGB", (W, H), BG)
    d = ImageDraw.Draw(img)
    if title:
        d.text((96, 80), title, font=font(54, True), fill=FG)
        d.line([(96, 158), (W - 96, 158)], fill=(48, 54, 61), width=2)
    return img, d


def card_title() -> Image.Image:
    img, d = canvas()
    d.text((W // 2, 400), "/dev/llm", font=font(150, True, mono=True), fill=FG, anchor="mm")
    d.text((W // 2, 540), "an LLM that can't make a robot arm late", font=font(56), fill=FG, anchor="mm")
    d.text((W // 2, 660), "QNX 8.0 · llama.cpp as a resource manager · a 1 kHz servo with a 500 µs deadline",
           font=font(32), fill=DIM, anchor="mm")
    d.text((W // 2, 950), "QNX Global Hackathon 2026", font=font(28), fill=DIM, anchor="mm")
    return img


def bullets(title: str, items: list[str], foot: str = "") -> Image.Image:
    img, d = canvas(title)
    y = 240
    for it in items:
        d.ellipse([110, y + 18, 126, y + 34], fill=BLUE)
        for k, line in enumerate(wrap(it, font(44), W - 300)):
            d.text((160, y + k * 60), line, font=font(44), fill=FG)
        y += 60 * len(wrap(it, font(44), W - 300)) + 40
    if foot:
        d.text((96, H - SUB_BAND - 90), foot, font=font(30), fill=DIM)
    return img


def wrap(text: str, f: ImageFont.FreeTypeFont, width: int) -> list[str]:
    out, cur = [], ""
    for w in text.split():
        t = (cur + " " + w).strip()
        if f.getlength(t) <= width:
            cur = t
        else:
            out.append(cur)
            cur = w
    return out + ([cur] if cur else [])


def card_arch() -> Image.Image:
    img, d = canvas("How it works: one QNX 8.0 machine, 7 CPUs")
    f, fb, fm = font(34), font(40, True), font(30, mono=True)

    def box(x0, y0, x1, y1, col, head, lines):
        d.rounded_rectangle([x0, y0, x1, y1], radius=18, outline=col, width=5)
        d.text((x0 + 36, y0 + 30), head, font=fb, fill=col)
        for k, ln in enumerate(lines):
            d.text((x0 + 36, y0 + 100 + k * 54), ln, font=f if not ln.startswith(" ") else fm, fill=FG)

    box(96, 220, 760, 760, BLUE, "cpu0: control",
        ["rt_servo: 2-link arm, IK + PID", "1 kHz, deadline 500 µs", "SCHED_FIFO priority 80",
         "released by a kernel timer pulse", " timer_create + SIGEV_PULSE", " MsgReceivePulse"])
    box(860, 220, W - 96, 760, ORANGE, "cpu1–6: cluster \"llm\" (0x7e)",
        ["devllm: resource manager at /dev/llm", "llama.cpp + ggml, priority 10",
         "16 readers batched per forward pass", "every worker thread inherits the cluster",
         " pthread_cluster_set_and_inherit()", " startup-x86 -c llm:0x7e"])
    d.text((W // 2, 830), "any client:  echo \"…\" > /dev/llm ; cat /dev/llm   ·   llmcat   ·   open/write/read",
           font=font(32, mono=True), fill=FG, anchor="mm")
    d.text((W // 2, 880), "each call is a QNX message; the server inherits the client's priority",
           font=font(30), fill=DIM, anchor="mm")
    return img


def card_code(title: str, path: str, ranges: list[tuple[int, int]], marks: list[str]) -> Image.Image:
    img, d = canvas(title)
    src = (ROOT / path).read_text().splitlines()
    f = font(30, mono=True)
    d.text((96, 190), path, font=font(30, mono=True), fill=DIM)
    y = 250
    for a, b in ranges:
        for n in range(a, b + 1):
            line = src[n - 1].replace("\t", "    ")[:84]
            hit = any(m in line for m in marks)
            if hit:
                d.rectangle([90, y - 4, W - 90, y + 40], fill=(31, 41, 55))
            d.text((96, y), f"{n:4d}", font=f, fill=DIM)
            d.text((200, y), line, font=f, fill=(255, 214, 102) if hit else FG)
            y += 44
        y += 22
    return img


def card_chart() -> Image.Image:
    img, d = canvas("300,000 servo cycles per case, wake latency")
    ch = Image.open(ROOT / "results/qnx-run4/jitter.png").convert("RGB")
    avail_h = H - 190 - SUB_BAND - 40
    s = min((W - 160) / ch.width, avail_h / ch.height)
    ch = ch.resize((int(ch.width * s), int(ch.height * s)), Image.LANCZOS)
    pad = Image.new("RGB", (ch.width + 24, ch.height + 24), (255, 255, 255))
    pad.paste(ch, (12, 12))
    img.paste(pad, ((W - pad.width) // 2, 180))
    return img


def card_close() -> Image.Image:
    img, d = canvas()
    lines = [("Honest numbers", font(60, True), FG),
             ("QNX 8.0 in a QEMU/KVM guest on a shared x86_64 Linux host. Not bare metal, not certified hardware.",
              font(34), FG),
             ("Late cycles in 300 s: A 0 · B 5 · C 49 of 300,000 · LLM 169 tok/s total over 16 clients (≈60 for one)",
              font(34), FG),
             ("Code, build scripts and every log: open source (MIT), link in the description", font(34), DIM),
             ("Built for the QNX Global Hackathon 2026", font(34), DIM)]
    y = 200
    for text, f, col in lines:
        for ln in wrap(text, f, W - 260):
            d.text((W // 2, y), ln, font=f, fill=col, anchor="mm")
            y += 64
        y += 34
    return img


CARDS = {
    "title": card_title,
    "problem": lambda: bullets("The problem", [
        "Robots and medical devices want an assistant on the machine: fault Q&A, run summaries, voice, no cloud.",
        "A 1 kHz servo has a contract with physics: a late cycle is tracking error.",
        "An LLM wants every core and every cache line.",
        "Usual fix: a second computer. Can a real-time OS make that unnecessary?"]),
    "arch": card_arch,
    "code1": lambda: card_code("A resource manager: the model is a file", "src/devllm/frontend_resmgr.c",
                               [(77, 80), (99, 104), (155, 158)], ["llm_read", "MsgReply", "resmgr_attach"]),
    "code2": lambda: card_code("A kernel timer pulse releases the servo", "src/platform/platform_qnx.c",
                               [(197, 204), (218, 221)], ["SIGEV_PULSE_INIT", "timer_create", "TIMER_PRECISE",
                                                          "MsgReceivePulse"]),
    "code3": lambda: card_code("A cluster every llama.cpp thread inherits", "src/platform/platform_qnx.c",
                               [(96, 97), (129, 135)], ["pthread_cluster_set_and_inherit", "_NTO_TCTL_RUNMASK"]),
    "chart": card_chart,
    "close": card_close,
}


# ---------- media helpers ---------------------------------------------------

def run(cmd: list[str]) -> None:
    subprocess.run(cmd, check=True)


def duration(path: Path) -> float:
    out = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", str(path)],
                         check=True, capture_output=True, text=True).stdout
    return float(out.strip())


def tts(piper: str, voice: str, text: str, out: Path) -> float:
    if not out.exists():
        subprocess.run([piper, "-m", voice, "--length-scale", "0.9", "-f", str(out)], input=say(text), text=True, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return duration(out)


def still(png: Path, secs: float, out: Path) -> None:
    run(["ffmpeg", "-y", "-loglevel", "error", "-loop", "1", "-framerate", str(FPS), "-i", str(png), "-t", f"{secs:.3f}",
         "-c:v", "libx264", "-preset", "medium", "-crf", "18", "-pix_fmt", "yuv420p", "-r", str(FPS), str(out)])


def fit(clip: Path, secs: float, out: Path) -> None:
    """Freeze the last frame so the clip lasts `secs`."""
    extra = max(0.0, secs - duration(clip))
    run(["ffmpeg", "-y", "-loglevel", "error", "-i", str(clip), "-vf", f"tpad=stop_mode=clone:stop_duration={extra:.3f}",
         "-t", f"{secs:.3f}", "-c:v", "libx264", "-preset", "medium", "-crf", "18", "-pix_fmt", "yuv420p",
         "-r", str(FPS), str(out)])


def chunks(text: str) -> list[str]:
    """Caption chunks of at most ~2 lines."""
    out = []
    for sent in re.split(r"(?<=[.:;?!])\s+", text):
        while len(sent) > 110:
            cut = max(sent.rfind(", ", 0, 100), sent.rfind(" ", 0, 90))
            out.append(sent[:cut + 1].strip())
            sent = sent[cut + 1:].strip()
        if sent:
            out.append(sent)
    return out


def ts(t: float) -> str:
    ms = int(round(t * 1000))
    return f"{ms // 3600000:02d}:{ms // 60000 % 60:02d}:{ms // 1000 % 60:02d},{ms % 1000:03d}"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--piper", default="")
    ap.add_argument("--voice", default="")
    ap.add_argument("--out", default=str(ROOT / "video/out"))
    a = ap.parse_args()
    out = Path(a.out)
    b = out / "build"
    b.mkdir(parents=True, exist_ok=True)
    rate = 22050
    audio = bytearray()
    srt, n_sub, t = [], 0, 0.0
    parts: list[Path] = []
    for sec in SECTIONS:
        narr = 0.0
        wav = b / f"{sec['id']}.wav"
        if sec["text"] and a.piper:
            narr = tts(a.piper, a.voice, sec["text"], wav)
        elif sec["text"]:
            narr = len(sec["text"].split()) / 2.6   # ~156 words/min reading pace for captions
        # visuals: render casts first to learn their length
        vis = []
        for v in sec["visual"]:
            if v[0] == "cast":
                mp4 = b / f"{v[1]}.mp4"
                if not mp4.exists():
                    run(["uv", "run", str(ROOT / "video/tools/render_cast.py"), str(ROOT / f"video/footage/{v[1]}.cast"),
                         str(mp4), "--qnx", "--banner", v[2], "--banner-sub", v[3], "--subtitle-band", str(SUB_BAND),
                         "--caption", "Real output from the QNX 8.0 guest (QEMU/KVM, 7 vCPUs) recorded over ssh on Dec 13, 2026"
                         if v[1] != "qnx_results" else "QNX run data from results/qnx-run4, tables made by rtstat and tokrate.py on the host"])
                vis.append(("clip", mp4, duration(mp4)))
            else:
                png = b / f"{v[1]}.png"
                CARDS[v[1]]().save(png)
                vis.append(("png", png, v[2]))
        fixed = sum(x[2] for x in vis if x[0] == "clip")
        total = max(LEAD + narr + TAIL, fixed + 1.5 * sum(1 for x in vis if x[0] == "png"),
                    max([x[2] for x in vis if x[0] == "png"] + [0]))
        free = total - fixed
        n_png = sum(1 for x in vis if x[0] == "png")
        for i, (kind, path, ln) in enumerate(vis):
            seg = b / f"{sec['id']}_{i}.mp4"
            if kind == "png":
                still(path, ln if ln and n_png == 1 and not sec["text"] else free / n_png, seg)
            else:
                last = i == len(vis) - 1
                fit(path, ln + (free if last and n_png == 0 else 0.0), seg)
            parts.append(seg)
        # narration audio, placed at t + LEAD
        start = int(round((t + LEAD) * rate)) * 2
        if a.piper and sec["text"]:
            with wave.open(str(wav)) as w:
                assert w.getframerate() == rate and w.getsampwidth() == 2 and w.getnchannels() == 1
                pcm = w.readframes(w.getnframes())
            end = start + len(pcm)
            if len(audio) < end:
                audio.extend(b"\0" * (end - len(audio)))
            audio[start:end] = pcm
        # captions spread over the narration by length
        if sec["text"]:
            cs = chunks(sec["text"])
            tot = sum(len(c) for c in cs)
            c0 = t + LEAD
            for c in cs:
                d = narr * len(c) / tot
                n_sub += 1
                srt.append(f"{n_sub}\n{ts(c0)} --> {ts(c0 + d - 0.05)}\n{c}\n")
                c0 += d
        t += total
    target = int(round(t * rate)) * 2
    audio.extend(b"\0" * max(0, target - len(audio)))
    with wave.open(str(b / "narration.wav"), "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(rate); w.writeframes(bytes(audio[:target]))
    (b / "parts.txt").write_text("".join(f"file '{p.name}'\n" for p in parts))
    run(["ffmpeg", "-y", "-loglevel", "error", "-f", "concat", "-safe", "0", "-i", str(b / "parts.txt"), "-c", "copy",
         str(b / "silent.mp4")])
    srt_path = out / "qnx-devllm-demo.srt"
    srt_path.write_text("\n".join(srt))
    style = ("FontName=DejaVu Sans,FontSize=13,PrimaryColour=&H00FFFFFF,OutlineColour=&H80000000,"
             "BackColour=&H99000000,BorderStyle=4,Outline=0,Shadow=0,MarginV=14,MarginL=60,MarginR=60")
    final = out / "qnx-devllm-demo.mp4"
    aud = ["-i", str(b / "narration.wav")] if a.piper else []
    acodec = ["-c:a", "aac", "-b:a", "160k", "-shortest"] if a.piper else ["-an"]
    run(["ffmpeg", "-y", "-loglevel", "error", "-i", str(b / "silent.mp4"), *aud,
         "-vf", f"subtitles={srt_path}:force_style='{style}'", "-c:v", "libx264", "-preset", "medium", "-crf", "18",
         "-pix_fmt", "yuv420p", *acodec, "-movflags", "+faststart", str(final)])
    print(f"{final}: {duration(final):.1f} s, {n_sub} captions")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
