/* See COPYRIGHT for copyright information. */

#ifndef JOS_KERN_SCHED_H
#define JOS_KERN_SCHED_H
#ifndef JOS_KERNEL
#error "This is a JOS kernel header; user programs should not #include it"
#endif

#include <inc/types.h>

struct Env;

_Noreturn void sched_yield(void);

void sched_after_switch(struct Env *prev);

void sched_resched_all(void);

_Noreturn void sched_idle(void);

#endif /* !JOS_KERN_SCHED_H */
