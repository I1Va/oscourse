/* Kernel threads: pthread_create()/pthread_join() analogues for JOS.
 *
 * In KSPACE configuration every environment is a kernel thread: there is no
 * user address space yet.  A kthread is an Env whose entry point is a C
 * function rather than an embedded ELF program.  Threads share the kernel
 * address space, have private kernel stacks and are scheduled preemptively on
 * any CPU allowed by their affinity mask.
 */
#ifndef JOS_KERN_KTHREAD_H
#define JOS_KERN_KTHREAD_H

#include <inc/types.h>
#include <inc/env.h>

typedef void *(*kthread_fn_t)(void *);

/* Create a thread that starts in fn(arg).  Returns 0 and stores the new
 * thread id in *tid.  The thread is immediately runnable.  The normal variant
 * allows all CPUs; the _affinity variant binds the thread from birth, which
 * is what pinned tests need. */
int kthread_create(envid_t *tid, kthread_fn_t fn, void *arg, const char *name);
int kthread_create_affinity(envid_t *tid, kthread_fn_t fn, void *arg,
                            const char *name, uint32_t cpumask);

/* Wait for a thread to finish and free its environment slot.  If retval is
 * non-NULL, the value passed to kthread_exit() is stored there. */
int kthread_join(envid_t tid, void **retval);

/* Terminate the calling thread.  Its slot is reclaimed by kthread_join(). */
_Noreturn void kthread_exit(void *retval);

/* Bind a thread to the CPUs in cpumask (bit i = CPU i).  tid == 0 selects the
 * calling thread.  A running thread that is no longer allowed on its current
 * CPU is preempted and migrated. */
int kthread_setaffinity(envid_t tid, uint32_t cpumask);
int kthread_getaffinity(envid_t tid, uint32_t *cpumask);

/* CPU currently running the thread, or -1 if it is not running. */
int kthread_get_cpu(envid_t tid);

/* Id of the calling thread. */
envid_t kthread_self(void);

/* Yield the CPU voluntarily. */
void kthread_yield(void);

#endif /* !JOS_KERN_KTHREAD_H */
