/* Real-time setup helpers shared by the processes (init time only). */
#ifndef UL_RT_H
#define UL_RT_H

/* Priorities, the same on QNX and Linux. The stack sits above 63 on purpose:
 * on QNX a non-root process may use any priority up to 63 (procnto without -P;
 * measured: the sandboxed advisor got SCHED_FIFO 62 and 63, 64 was refused
 * with EPERM), so only priorities above 63 are out of reach of everything
 * that is not root. Linux gives unprivileged processes no real-time priority
 * at all (RLIMIT_RTPRIO 0), and accepts these numbers (max 99). */
#define UL_PRIO_WATCHDOG   81
#define UL_PRIO_LOOP       80
#define UL_PRIO_SPIN_CTL   76  /* fault_injector spin: its controller ... */
#define UL_PRIO_SPIN       75  /* ... and the spinners: above jointd and loopd, below the loop */
#define UL_PRIO_JOINTD     70
#define UL_PRIO_LOOPD      65
#define UL_PRIO_UNPRIV_MAX 63  /* QNX: highest priority a non-root process can take */

/* Restrict the calling thread (and threads it creates) to the cores in `mask`. */
int ul_rt_runmask(unsigned mask);
/* Pin the calling thread (and threads it creates) to one core. */
int ul_rt_pin_core(unsigned core);
/* SCHED_FIFO at `prio` for the calling thread. */
int ul_rt_fifo(int prio);
/* Lock all current and future pages and pre-fault `stack_bytes` of stack. */
int ul_rt_lock_memory(unsigned stack_bytes);

#endif
