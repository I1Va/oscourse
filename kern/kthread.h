#ifndef JOS_KERN_KTHREAD_H
#define JOS_KERN_KTHREAD_H

#include <inc/types.h>
#include <inc/env.h>

typedef void *(*kthread_fn_t)(void *);

int kthread_create(envid_t *tid, kthread_fn_t fn, void *arg, const char *name);
int kthread_create_affinity(envid_t *tid, kthread_fn_t fn, void *arg,
                            const char *name, uint32_t cpumask);

int kthread_join(envid_t tid, void **retval);

_Noreturn void kthread_exit(void *retval);

int kthread_setaffinity(envid_t tid, uint32_t cpumask);
int kthread_getaffinity(envid_t tid, uint32_t *cpumask);

int kthread_get_cpu(envid_t tid);

envid_t kthread_self(void);

void kthread_yield(void);

#endif
