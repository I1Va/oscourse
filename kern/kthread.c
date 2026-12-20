#include <inc/assert.h>
#include <inc/error.h>
#include <inc/memlayout.h>
#include <inc/x86.h>

#include <kern/cpu.h>
#include <kern/env.h>
#include <kern/kthread.h>
#include <kern/lapic.h>
#include <kern/sched.h>

static void
kthread_entry(void) {
    struct Env *self = curenv;
    if (!self || !self->env_start_fn)
        panic("kthread_entry: env=%p id=%08x status=%u name=%s fn=%p rip=%p cpu=%d",
              self, self ? self->env_id : 0, self ? self->env_status : 0,
              (self && self->env_name) ? self->env_name : "-",
              self ? (void *)self->env_start_fn : NULL,
              self ? (void *)self->env_tf.tf_rip : NULL, self ? self->env_cpu : -1);

    void *retval = self->env_start_fn(self->env_start_arg);
    kthread_exit(retval);
}

int
kthread_create(envid_t *tid, kthread_fn_t fn, void *arg, const char *name) {
    return kthread_create_affinity(tid, fn, arg, name, cpu_present_mask());
}

int
kthread_create_affinity(envid_t *tid, kthread_fn_t fn, void *arg,
                        const char *name, uint32_t cpumask) {
    if (!fn) return -E_INVAL;
    cpumask &= cpu_present_mask();
    if (cpumask == 0) return -E_INVAL;

    struct Env *env;
    uint64_t flags = spin_lock_irqsave(&env_lock);
    int r = env_alloc_locked(&env, curenv ? curenv->env_id : 0, ENV_TYPE_KERNEL);
    if (r < 0) {
        spin_unlock_irqrestore(&env_lock, flags);
        return r;
    }

    env->env_start_fn = fn;
    env->env_start_arg = arg;
    env->env_name = name;
    env->env_affinity = cpumask;
    env->env_tf.tf_rip = (uintptr_t)kthread_entry;
    /* env_alloc() leaves rsp at the top of the private stack.  A C function
     * expects the same layout as after a call instruction: rsp % 16 == 8. */
    env->env_tf.tf_rsp -= 8;
    env->env_tf.tf_rflags = FL_IF;
    env->env_status = ENV_RUNNABLE;

    envid_t id = env->env_id;
    spin_unlock_irqrestore(&env_lock, flags);

    if (tid) *tid = id;
    sched_resched_all();
    return 0;
}

int
kthread_join(envid_t tid, void **retval) {
    if (tid == 0) return -E_INVAL;

    for (;;) {
        uint64_t flags = spin_lock_irqsave(&env_lock);

        struct Env *target = &envs[ENVX(tid)];
        if (target->env_status == ENV_FREE || target->env_id != tid) {
            spin_unlock_irqrestore(&env_lock, flags);
            return -E_BAD_ENV;
        }
        if (target == curenv) {
            spin_unlock_irqrestore(&env_lock, flags);
            return -E_INVAL;
        }

        if (target->env_status == ENV_DYING) {
            /* kthread_exit() marks the thread DYING before it switches away.
             * The slot may only be recycled once the exiting CPU has left the
             * thread's stack; sched_after_switch()/sched_idle_enter() set
             * env_cpu to -1 at that point. */
            if (target->env_cpu >= 0) {
                spin_unlock_irqrestore(&env_lock, flags);
                sys_yield();
                continue;
            }

            void *value = target->env_exit_value;
            env_free_locked(target);
            spin_unlock_irqrestore(&env_lock, flags);
            if (retval) *retval = value;
            return 0;
        }

        /* Block until the target exits.  kthread_exit() scans for blocked
         * joiners and makes them runnable again. */
        curenv->env_join_target = tid;
        curenv->env_status = ENV_NOT_RUNNABLE;
        spin_unlock_irqrestore(&env_lock, flags);

        /* sys_yield() saves this thread's context, so that when it is woken
         * up execution continues at the top of this loop. */
        sys_yield();
        /* Woken up: re-check the target state. */
    }
}

_Noreturn void
kthread_exit(void *retval) {
    struct Env *self = curenv;
    if (!self) panic("kthread_exit: no current thread");

    uint64_t flags = spin_lock_irqsave(&env_lock);
    self->env_exit_value = retval;
    self->env_status = ENV_DYING;
    self->env_reap_pending = false;

    for (uint32_t i = 0; i < NENV; i++) {
        struct Env *waiter = &envs[i];
        if (waiter->env_status == ENV_NOT_RUNNABLE &&
            waiter->env_join_target == self->env_id) {
            waiter->env_join_target = 0;
            waiter->env_status = ENV_RUNNABLE;
        }
    }
    spin_unlock_irqrestore(&env_lock, flags);

    /* Wake up an idle CPU so that the joiner is re-examined promptly. */
    sched_resched_all();

    cli();
    sched_yield();
}

int
kthread_setaffinity(envid_t tid, uint32_t cpumask) {
    cpumask &= cpu_present_mask();
    if (cpumask == 0) return -E_INVAL;

    uint64_t flags = spin_lock_irqsave(&env_lock);
    struct Env *env;
    int r = envid2env(tid, &env, false);
    if (r < 0) {
        spin_unlock_irqrestore(&env_lock, flags);
        return r;
    }

    env->env_affinity = cpumask;

    bool migrate_self = (env == curenv) && !(cpumask & (1u << cpu_index()));
    bool migrate_remote = false;
    int remote_cpu = env->env_cpu;
    if (env->env_status == ENV_RUNNING && remote_cpu >= 0 &&
        !(cpumask & (1u << remote_cpu)))
        migrate_remote = true;

    spin_unlock_irqrestore(&env_lock, flags);

    if (migrate_remote && remote_cpu < (int)ncpu)
        lapic_send_ipi(cpus[remote_cpu].lapic_id, T_LAPIC_RESCHED);
    sched_resched_all();

    if (migrate_self) sys_yield();
    return 0;
}

int
kthread_getaffinity(envid_t tid, uint32_t *cpumask) {
    if (!cpumask) return -E_INVAL;

    uint64_t flags = spin_lock_irqsave(&env_lock);
    struct Env *env;
    int r = envid2env(tid, &env, false);
    if (r == 0) *cpumask = env->env_affinity;
    spin_unlock_irqrestore(&env_lock, flags);
    return r;
}

int
kthread_get_cpu(envid_t tid) {
    uint64_t flags = spin_lock_irqsave(&env_lock);
    struct Env *env;
    int r = envid2env(tid, &env, false);
    int cpu = (r == 0) ? env->env_cpu : -1;
    spin_unlock_irqrestore(&env_lock, flags);
    return cpu;
}

envid_t
kthread_self(void) {
    return curenv ? curenv->env_id : 0;
}

void
kthread_yield(void) {
    /* sys_yield() saves the caller's context; calling sched_yield() directly
     * would resume this thread from a stale Trapframe. */
    sys_yield();
}
