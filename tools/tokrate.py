#!/usr/bin/env python3
"""Throughput from a devllm --token-log CSV (t_ns,job,event,count).

aggregate tok/s = all tokens / (last token - first token), across every
concurrent stream; TTFT = first token - start, per reply."""
import csv, statistics, sys

for path in sys.argv[1:]:
    start, first, toks = {}, {}, []
    with open(path) as f:
        for r in csv.DictReader(f):
            t, j, ev = int(r["t_ns"]), r["job"], r["event"]
            if ev == "start":
                start[j] = t
            elif ev == "token":
                toks.append(t)
                first.setdefault(j, t)
    span = (max(toks) - min(toks)) / 1e9
    ttft = sorted((first[j] - start[j]) / 1e6 for j in first if j in start)
    p90 = ttft[int(0.9 * (len(ttft) - 1))]
    print(f"{path}: {len(first)} replies, {len(toks)} tokens, "
          f"{len(toks) / span:.1f} tok/s aggregate over {span:.0f} s, "
          f"TTFT median {statistics.median(ttft):.0f} ms / p90 {p90:.0f} ms")
