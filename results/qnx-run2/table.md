| run | sched | cycles | misses | skipped | wake p50 (us) | wake p99.9 (us) | wake max (us) | resp max (us) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| A_alone_cycles.csv | SCHED_FIFO/80 cpu0 | 299995 | 11 | 5 | 47.6 | 61.0 | 922.9 | 923.8 |
| B_llm_fenced_cycles.csv | SCHED_FIFO/80 cpu0 | 299993 | 12 | 7 | 39.3 | 63.3 | 900.5 | 901.4 |
| C_llm_unfenced_cycles.csv | SCHED_FIFO/80 cpu0 | 299963 | 42 | 37 | 47.0 | 90.7 | 998.3 | 999.5 |
