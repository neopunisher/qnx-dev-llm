# /// script
# requires-python = ">=3.11"
# dependencies = ["pillow"]
# ///
"""render_charts.py - animate the rtstat SVG timelines (left-to-right reveal) into
a 1920x1080 MP4 with the "LINUX STAND-IN - NOT QNX" banner on every frame.

usage: uv run video/tools/render_charts.py OUT.mp4 TITLE1=chart1.svg TITLE2=chart2.svg ...
       [--caption TEXT] [--qnx --banner "QNX 8.0 GUEST" --banner-sub TEXT]  (--qnx only for charts from QNX logs)
Needs rsvg-convert and ffmpeg on PATH.
"""
from __future__ import annotations

import argparse
import io
import subprocess

from PIL import Image, ImageDraw, ImageFont

W, H, FPS = 1920, 1080, 30
BANNER_H, FOOTER_H, MARGIN = 96, 48, 48
SANS = "/System/Library/Fonts/HelveticaNeue.ttc"


def svg_png(path: str, width: int) -> Image.Image:
    png = subprocess.run(["rsvg-convert", "-w", str(width), "-b", "white", path],
                         check=True, capture_output=True).stdout
    return Image.open(io.BytesIO(png)).convert("RGB")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("charts", nargs="+", help="TITLE=path.svg")
    ap.add_argument("--banner", default="LINUX STAND-IN – NOT QNX")
    ap.add_argument("--caption", default="rtstat timelines, results/linux-run2 (Dec 10, 2026, SCHED_OTHER). Not QNX.")
    ap.add_argument("--banner-sub", default="measurement method demo · QNX numbers pending")
    ap.add_argument("--qnx", action="store_true", help="blue banner, for charts made from QNX logs only")
    ap.add_argument("--reveal", type=float, default=4.0)
    ap.add_argument("--hold", type=float, default=2.5)
    a = ap.parse_args()
    if a.qnx and "NOT QNX" in a.banner:
        ap.error("--qnx needs its own --banner text")

    big = ImageFont.truetype(SANS, 46, index=1)
    mid = ImageFont.truetype(SANS, 40, index=1)
    small = ImageFont.truetype(SANS, 24)

    base = Image.new("RGB", (W, H), (255, 255, 255))
    d = ImageDraw.Draw(base)
    d.rectangle([0, 0, W, BANNER_H], fill=(11, 92, 173) if a.qnx else (191, 90, 0))
    d.text((MARGIN, BANNER_H // 2), a.banner, font=big, fill=(255, 255, 255), anchor="lm")
    d.text((W - MARGIN, BANNER_H // 2), a.banner_sub, font=small, fill=(255, 236, 214), anchor="rm")
    d.rectangle([0, H - FOOTER_H, W, H], fill=(246, 248, 250))
    d.text((MARGIN, H - FOOTER_H // 2), a.caption, font=small, fill=(87, 96, 106), anchor="lm")

    ff = subprocess.Popen(
        ["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{W}x{H}",
         "-r", str(FPS), "-i", "-", "-c:v", "libx264", "-crf", "18", "-pix_fmt", "yuv420p",
         "-movflags", "+faststart", a.out], stdin=subprocess.PIPE)
    assert ff.stdin
    nframes = 0
    for spec in a.charts:
        title, path = spec.split("=", 1)
        chart = svg_png(path, W - 2 * MARGIN)
        top = BANNER_H + 90
        if chart.height > H - FOOTER_H - top - 10:
            chart = chart.resize((int(chart.width * (H - FOOTER_H - top - 10) / chart.height),
                                  H - FOOTER_H - top - 10))
        left = (W - chart.width) // 2
        frame0 = base.copy()
        ImageDraw.Draw(frame0).text((W // 2, BANNER_H + 45), title, font=mid, fill=(31, 35, 40), anchor="mm")
        # the SVG plot area starts at x=70 of 1100; keep axes and titles visible, wipe the data
        plot_x0 = int(chart.width * 70 / 1100)
        n_rev, n_hold = int(a.reveal * FPS), int(a.hold * FPS)
        for i in range(n_rev + n_hold):
            f = frame0.copy()
            frac = min(1.0, (i + 1) / n_rev)
            f.paste(chart, (left, top))
            x_cut = plot_x0 + int((chart.width - plot_x0) * frac)
            if frac < 1.0:
                # cover the not-yet-revealed part of the data area (below the 2 title lines)
                ImageDraw.Draw(f).rectangle([left + x_cut, top + int(chart.height * 55 / 420),
                                             left + chart.width, top + int(chart.height * 372 / 420)],
                                            fill=(255, 255, 255))
            ff.stdin.write(f.tobytes())
            nframes += 1
    ff.stdin.close()
    ff.wait()
    print(f"{a.out}: {nframes / FPS:.1f}s")
    return ff.returncode


if __name__ == "__main__":
    raise SystemExit(main())
