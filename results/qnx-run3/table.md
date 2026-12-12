| run | sched | cycles | misses | skipped | wake p50 (us) | wake p99.9 (us) | wake max (us) | resp max (us) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| A_alone_cycles.csv | SCHED_FIFO/80 cpu0 | 299982 | 29 | 18 | 48.1 | 64.9 | 933.2 | 934.2 |
| B_llm_fenced_cycles.csv | SCHED_FIFO/80 cpu0 | 299967 | 52 | 33 | 50.0 | 95.7 | 985.2 | 986.3 |
| C_llm_unfenced_cycles.csv | SCHED_FIFO/80 cpu0 | 299932 | 87 | 68 | 47.7 | 96.5 | 997.3 | 997.7 |
