| run | sched | cycles | misses | skipped | wake p50 (us) | wake p99.9 (us) | wake max (us) | resp max (us) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| A_alone_cycles.csv | SCHED_OTHER (FIFO denied: Operation not permitted) cpu11 | 59914 | 546 | 86 | 2.7 | 2185.0 | 3482.9 | 3484.5 |
| B_llm_fenced_cycles.csv | SCHED_OTHER (FIFO denied: Operation not permitted) cpu11 | 59835 | 1685 | 165 | 3.8 | 2482.8 | 6783.8 | 6786.8 |
| C_llm_unfenced_cycles.csv | SCHED_OTHER (FIFO denied: Operation not permitted) cpu11 | 59677 | 2190 | 323 | 3.0 | 2882.0 | 10126.9 | 10129.2 |
