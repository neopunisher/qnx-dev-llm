/*
 * platform.h - the only place where QNX and Linux differ.
 *
 * Everything outside src/platform/ is plain C11/POSIX and builds on both.
 *   platform_qnx.c   : ClockPeriod, timer_create + SIGEV_PULSE, MsgReceivePulse,
 *                      ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET_INHERIT), SCHED_FIFO.
 *   platform_posix.c : clock_nanosleep(TIMER_ABSTIME), sched_setaffinity,
 *                      SCHED_FIFO if permitted, otherwise SCHED_OTHER (reported).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef CT_PLATFORM_H
#define CT_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Monotonic clock in nanoseconds. */
uint64_t plat_now_ns(void);

/* Name of the backend, e.g. "qnx" or "linux". */
const char *plat_name(void);

/*
 * One-time process setup for a real-time process: lock memory, and on QNX
 * optionally shorten the system tick (tick_ns == 0 leaves it alone).
 * Returns 0 on success; failures are reported but non-fatal.
 */
int plat_rt_process_init(uint64_t tick_ns);

/*
 * Make the calling thread real-time: SCHED_FIFO at `prio` (if prio > 0) and
 * pinned to `cpu` (if cpu >= 0). Writes a human-readable description of what
 * was actually achieved into `mode` (e.g. "SCHED_FIFO/80 cpu0" or
 * "SCHED_OTHER (FIFO denied: EPERM) cpu0"). Returns 1 if real-time
 * scheduling was obtained, 0 if it fell back, -1 on hard error.
 */
int plat_make_thread_rt(int prio, int cpu, char *mode, size_t mode_len);

/*
 * Restrict the calling thread AND threads it creates later to the CPUs in
 * `mask` (bit n = CPU n). Used by the LLM server so llama.cpp worker threads
 * stay off the control core. Returns 0 on success.
 */
int plat_restrict_cpus_inherit(uint64_t mask);

/* Number of online CPUs. */
int plat_num_cpus(void);

/* Periodic release source. */
typedef struct plat_timer plat_timer;

/* Start a periodic timer; the first release is one period from now. */
plat_timer *plat_timer_start(uint64_t period_ns);

/*
 * Block until the next release. *release_ns receives the ideal (scheduled)
 * release time of the job about to run. Returns the number of releases that
 * were skipped because the caller overran (0 in the normal case), or -1.
 */
int plat_timer_wait(plat_timer *t, uint64_t *release_ns);

void plat_timer_stop(plat_timer *t);

#ifdef __cplusplus
}
#endif
#endif
