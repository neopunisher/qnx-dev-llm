# /// script
# requires-python = ">=3.10"
# dependencies = ["matplotlib"]
# ///
"""plot_jitter.py - the headline chart: servo wake latency with and without the LLM.

Draws, for each scenario, the fraction of 1 kHz servo cycles whose wake latency
exceeds x (an exceedance curve, log y), with the 500 us deadline marked. A curve
that stays left of the deadline line all the way down means no late cycles.
Skipped releases (a whole period lost) count as exceeding everything.

usage: uv run tools/plot_jitter.py OUT.svg TITLE LABEL=cycles.csv [LABEL=cycles.csv ...]
"""
from __future__ import annotations

import csv
import math
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

# validated categorical slots 1-3 (blue, orange, aqua); direct labels carry identity
COLORS = ["#257de0", "#f47230", "#00b894"]
TEXT, TEXT2, GRID = "#191919", "#666666", "#e6e6e6"
DEADLINE_US = 500.0


def load(path: str) -> tuple[list[float], int, int]:
    wake, skipped, misses = [], 0, 0
    with open(path) as f:
        for row in csv.DictReader(line for line in f if not line.startswith("#")):
            wake.append(int(row["wake_ns"]) / 1000.0)
            skipped += int(row["skipped"])
            # same rule as rt_servo: lost releases + cycles that finished past the deadline
            misses += int(row["skipped"]) + (int(row["resp_ns"]) > DEADLINE_US * 1000)
    return wake, skipped, misses


def main() -> int:
    if len(sys.argv) < 4:
        print(__doc__, file=sys.stderr)
        return 2
    out, title, runs = sys.argv[1], sys.argv[2], sys.argv[3:]
    fig, ax = plt.subplots(figsize=(9, 5.2), dpi=100)
    xmax = 1100.0
    ends = []
    for i, spec in enumerate(runs):
        label, path = spec.split("=", 1)
        wake, skipped, misses = load(path)
        n = len(wake) + skipped
        wake.sort()
        xs, ys = [], []
        # exceedance: P(latency > x); skipped releases sit above every x
        for k, w in enumerate(wake):
            xs.append(min(w, xmax))
            ys.append((len(wake) - k + skipped) / n)
        ax.step(xs, ys, where="post", color=COLORS[i], lw=2)
        ax.plot([xs[-1]], [ys[-1]], "o", ms=8, color=COLORS[i], mec="white", mew=2)
        ends.append([math.log10(ys[-1]), xs[-1], ys[-1], f"{label}\n{misses:,} late of {n:,}", COLORS[i]])
    # direct labels in a column right of the curves, nudged apart (>= 0.62 decade)
    ends.sort(key=lambda e: e[0], reverse=True)
    for k in range(1, len(ends)):
        ends[k][0] = min(ends[k][0], ends[k - 1][0] - 0.62)
    lx = xmax * 1.03
    for ly, x, y, text, col in ends:
        ax.annotate(text, xy=(x, y), xytext=(lx, 10 ** ly), va="center", fontsize=9.5, color=TEXT,
                    arrowprops=dict(arrowstyle="-", color=col, lw=1))
    ax.axvline(DEADLINE_US, color=TEXT2, lw=1, ls=(0, (4, 3)))
    ax.text(DEADLINE_US + 8, 0.5, "500 µs deadline", color=TEXT2, fontsize=9, va="top")
    ax.set_yscale("log")
    ax.set_ylim(1e-6, 1.2)
    ax.set_xlim(0, xmax * 1.45)
    ax.set_xlabel("servo wake latency after its ideal release time (µs)", color=TEXT2)
    ax.set_ylabel("fraction of cycles later than x", color=TEXT2)
    ax.set_title(title, loc="left", color=TEXT, fontsize=12)
    ax.grid(True, which="major", color=GRID, lw=0.8)
    for s in ("top", "right"):
        ax.spines[s].set_visible(False)
    for s in ("left", "bottom"):
        ax.spines[s].set_color(GRID)
    ax.tick_params(colors=TEXT2)
    fig.tight_layout()
    fig.savefig(out)
    png = out.rsplit(".", 1)[0] + ".png"
    fig.savefig(png, dpi=200)
    print(f"wrote {out} and {png}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
