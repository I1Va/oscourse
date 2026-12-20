#include <inc/assert.h>
#include <inc/memlayout.h>
#include <inc/stdio.h>
#include <inc/x86.h>

#include <kern/cpu.h>
#include <kern/env.h>
#include <kern/lapic.h>
#include <kern/sched.h>

struct spinlock env_lock = SPINLOCK_INITIALIZER("env");

static struct Env *
pick_next(struct Cpu *cpu) {
    uint32_t start = cpu->sched_cursor;

    for (uint32_t i = 0; i < NENV; i++) {
        uint32_t index = (start + i) % NENV;
        struct Env *env = &envs[index];
        if (env->env_status != ENV_RUNNABLE) continue;
        if (!(env->env_affinity & (1u << cpu->index))) continue;

        cpu->sched_cursor = (index + 1) % NENV;
        return env;
    }
    return NULL;
}

static void
sched_validate_tf(const struct Env *env) {
    uintptr_t top = env_stack_top(env->env_id);
    uintptr_t bottom = top - PROG_STACK_SIZE;
    uintptr_t rsp = env->env_tf.tf_rsp;

    if (rsp < bottom || rsp > top)
        panic("env %08x: bad saved rsp %p, rip %p, status %u, stack [%p,%p]",
              env->env_id, (void *)rsp, (void *)env->env_tf.tf_rip,
              env->env_status, (void *)bottom, (void *)top);
    if (env->env_tf.tf_rip == 0)
        panic("env %08x: zero saved rip (status %u)", env->env_id, env->env_status);
}

void
sched_after_switch(struct Env *prev) {
    if (!prev) return;

    spin_lock(&env_lock);
    if (prev->env_status == ENV_RUNNING) {
        prev->env_status = ENV_RUNNABLE;
    } else if (prev->env_status == ENV_DYING) {
        prev->env_cpu = -1;
        if (prev->env_reap_pending) env_free_locked(prev);
    }
    spin_unlock(&env_lock);
}

void
sched_resched_all(void) {
    if (__atomic_load_n(&ncpu_online, __ATOMIC_RELAXED) > 1)
        lapic_send_ipi_all_but_self(T_LAPIC_RESCHED);
}

_Noreturn void
sched_idle(void) {
    for (;;) {
        sti();
        asm volatile("hlt" ::: "memory");
        cli();

        sched_yield();
    }
}

_Noreturn void
sched_idle_enter(struct Env *prev) {
    if (prev) {
        spin_lock(&env_lock);
        if (prev->env_status == ENV_RUNNING) {
            prev->env_status = ENV_RUNNABLE;
        } else if (prev->env_status == ENV_DYING) {
            prev->env_cpu = -1;
            if (prev->env_reap_pending) env_free_locked(prev);
        }
        spin_unlock(&env_lock);
    }
    sched_idle();
}

_Noreturn static void
switch_to_idle(struct Env *prev) {
    struct Cpu *cpu = cpu_self();
    uintptr_t stack_top = (uintptr_t)cpu->idle_stack + sizeof(cpu->idle_stack);

    asm volatile("movq %0, %%rsp\n\tmovq %1, %%rdi\n\tcall sched_idle_enter" ::"r"(
                         stack_top),
                 "r"(prev)
                 : "memory");
    __builtin_unreachable();
}

_Noreturn void
sched_yield(void) {
    struct Cpu *cpu = cpu_self();
    struct Env *prev = cpu->cur_env;
    struct Env *next;

    assert(!(read_rflags() & FL_IF));

    spin_lock(&env_lock);
    next = pick_next(cpu);

    if (next == NULL) {
        cpu->cur_env = NULL;
        spin_unlock(&env_lock);
        switch_to_idle(prev);
    }

    next->env_status = ENV_RUNNING;
    next->env_cpu = (int32_t)cpu->index;
    next->env_runs++;
    cpu->cur_env = next;

    sched_validate_tf(next);

    struct Env *previous = (next == prev) ? NULL : prev;

    spin_unlock(&env_lock);
    env_pop_tf(&next->env_tf, previous);
}
