| run | sched | cycles | misses | skipped | wake p50 (us) | wake p99.9 (us) | wake max (us) | resp max (us) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| A_alone_cycles.csv | SCHED_FIFO/80 cpu0 | 300000 | 0 | 0 | 41.8 | 61.2 | 402.4 | 403.1 |
| B_llm_fenced_cycles.csv | SCHED_FIFO/80 cpu0 | 299998 | 5 | 2 | 39.8 | 84.1 | 789.8 | 791.0 |
| C_llm_unfenced_cycles.csv | SCHED_FIFO/80 cpu0 | 299960 | 49 | 40 | 50.8 | 95.9 | 857.6 | 858.0 |
