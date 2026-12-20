/* See COPYRIGHT for copyright information. */

#ifndef JOS_KERN_ENV_H
#define JOS_KERN_ENV_H

#include <inc/env.h>

#include <kern/cpu.h>
#include <kern/spinlock.h>

/* All environments */
extern struct Env *envs;
extern struct Segdesc32 gdt[];

/* Global lock protecting the envs[] array and every scheduler field in
 * struct Env.  Scheduler entry points take it with interrupts disabled. */
extern struct spinlock env_lock;

void env_init(void);

/* env_alloc()/env_free() take env_lock themselves; the _locked variants
 * expect the caller to hold it. */
int env_alloc(struct Env **penv, envid_t parent_id, enum EnvType type);
int env_alloc_locked(struct Env **penv, envid_t parent_id, enum EnvType type);
void env_free(struct Env *env);
void env_free_locked(struct Env *env);
void env_create(uint8_t *binary, size_t size, enum EnvType type);
void env_destroy(struct Env *env);

int envid2env(envid_t envid, struct Env **env_store, bool checkperm);

/* Resume the saved Trapframe of `next`.  `prev` is the environment that was
 * running on this CPU before the switch (or NULL when coming from idle); it is
 * made runnable again only after the stack has been switched, which is what
 * makes preemptive migration safe.  Implemented in entry.S. */
_Noreturn void env_pop_tf(struct Trapframe *tf, struct Env *prev);

/* sys_yield()/sys_exit() support.  csys_yield fills curenv->env_tf from the
 * callee-saved registers saved by the assembly stub and schedules. */
_Noreturn void csys_yield(uint64_t *saved_callee, uintptr_t rip, uintptr_t rsp);
_Noreturn void csys_exit(void);

#ifdef CONFIG_KSPACE
extern void sys_exit(void);
extern void sys_yield(void);
#endif

/* Without this extra macro, we couldn't pass macros like TEST to
 * ENV_CREATE because of the C pre-processor's argument prescan rule */
#define ENV_PASTE3(x, y, z) x##y##z

#define ENV_CREATE_KERNEL_TYPE(x)                               \
    do {                                                        \
        extern uint8_t ENV_PASTE3(_binary_obj_, x, _start)[];   \
        extern uint8_t ENV_PASTE3(_binary_obj_, x, _end)[];     \
        env_create(ENV_PASTE3(_binary_obj_, x, _start),         \
                   ENV_PASTE3(_binary_obj_, x, _end) -          \
                           ENV_PASTE3(_binary_obj_, x, _start), \
                   ENV_TYPE_KERNEL);                            \
    } while (0)

#define ENV_CREATE(x, type)                                     \
    do {                                                        \
        extern uint8_t ENV_PASTE3(_binary_obj_, x, _start)[];   \
        extern uint8_t ENV_PASTE3(_binary_obj_, x, _end)[];     \
        env_create(ENV_PASTE3(_binary_obj_, x, _start),         \
                   ENV_PASTE3(_binary_obj_, x, _end) -          \
                           ENV_PASTE3(_binary_obj_, x, _start), \
                   type);                                       \
    } while (0)

#endif /* !JOS_KERN_ENV_H */
