| run | sched | cycles | misses | skipped | wake p50 (us) | wake p99.9 (us) | wake max (us) | resp max (us) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| A_alone_cycles.csv | SCHED_FIFO/80 cpu0 | 299758 | 426 | 242 | 52.3 | 349.1 | 1002.1 | 1004.2 |
| B_llm_fenced_cycles.csv | SCHED_FIFO/80 cpu0 | 297378 | 4415 | 2622 | 47.5 | 885.9 | 3873.9 | 4104.9 |
| C_llm_unfenced_cycles.csv | SCHED_FIFO/80 cpu0 | 299688 | 673 | 312 | 47.2 | 534.4 | 1046.3 | 1050.5 |
