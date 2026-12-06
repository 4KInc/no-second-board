/* Real-time setup helpers shared by the processes (init time only). */
#ifndef UL_RT_H
#define UL_RT_H

/* Restrict the calling thread (and threads it creates) to the cores in `mask`. */
int ul_rt_runmask(unsigned mask);
/* Pin the calling thread (and threads it creates) to one core. */
int ul_rt_pin_core(unsigned core);
/* SCHED_FIFO at `prio` for the calling thread. */
int ul_rt_fifo(int prio);
/* Lock all current and future pages and pre-fault `stack_bytes` of stack. */
int ul_rt_lock_memory(unsigned stack_bytes);

#endif
