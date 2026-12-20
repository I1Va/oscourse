/* See COPYRIGHT for copyright information. */

#ifndef JOS_KERN_SCHED_H
#define JOS_KERN_SCHED_H
#ifndef JOS_KERNEL
#error "This is a JOS kernel header; user programs should not #include it"
#endif

#include <inc/types.h>

struct Env;

_Noreturn void sched_yield(void);

/* Called by env_pop_tf() from the new stack after a context switch. */
void sched_after_switch(struct Env *prev);

/* Poke all other online CPUs so that they reschedule immediately (used when a
 * thread is created or its affinity changes). */
void sched_resched_all(void);

/* Per-CPU idle loop, entered on the CPU's private idle stack. */
_Noreturn void sched_idle(void);

#endif /* !JOS_KERN_SCHED_H */
