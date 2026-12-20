/* SMP scheduler.
 *
 * There is one global runnable set (the envs[] array).  Each CPU scans it
 * round-robin for the first ENV_RUNNABLE environment whose affinity mask
 * contains that CPU.  A runnable thread can therefore be picked up by any
 * allowed CPU; that is how load balancing and migration are implemented.
 *
 * Context-switch protocol:
 *   - sched_yield() runs with interrupts disabled and holds env_lock only while
 *     it inspects/modifies scheduler state.
 *   - The previous environment stays ENV_RUNNING until the new stack is
 *     installed: another CPU may not pick it up and reuse its kernel stack
 *     while this CPU is still executing on that stack.
 *   - env_pop_tf() switches RSP first and then calls sched_after_switch(),
 *     which makes the previous environment runnable from the safety of the
 *     new stack.
 *   - When nothing is runnable, the CPU switches to its private idle stack
 *     before enabling interrupts and halting.
 */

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

/* Every kernel thread owns a PROG_STACK_SIZE region below
 * kernel_thread_stacks; the index in env_id selects it.  A saved RSP outside
 * that range means the Trapframe was corrupted (or a stack was reused while
 * still live), and resuming it would fault with a bad stack and turn into a
 * triple fault.  Fail loudly instead. */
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

    /* Interrupts are still disabled here (env_pop_tf restores them only when
     * it returns to the new thread), so a plain spinlock is enough. */
    spin_lock(&env_lock);
    if (prev->env_status == ENV_RUNNING) {
        prev->env_status = ENV_RUNNABLE;
    } else if (prev->env_status == ENV_DYING) {
        /* The previous thread's stack is no longer in use.  This is the point
         * at which it becomes safe to recycle its slot. */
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

        /* The timer interrupt normally performs the reschedule before hlt
         * returns; this call covers spurious wakeups. */
        sched_yield();
    }
}

/* Entered from switch_to_idle() after RSP has been moved to the private idle
 * stack.  Only now is it safe to make the previous environment runnable: its
 * kernel stack is no longer in use by this CPU. */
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

    /* From this point on no stack frame of the previous context is used.
     * sched_idle_enter() runs on the idle stack and publishes prev. */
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
        /* Keep prev ENV_RUNNING until sched_idle_enter() has switched to the
         * idle stack; otherwise another CPU could resume it on a stack this
         * CPU is still using. */
        cpu->cur_env = NULL;
        spin_unlock(&env_lock);
        switch_to_idle(prev);
    }

    next->env_status = ENV_RUNNING;
    next->env_cpu = (int32_t)cpu->index;
    next->env_runs++;
    cpu->cur_env = next;

    sched_validate_tf(next);

    /* If the same thread continues (e.g. it is the only runnable one), there is
     * no previous environment to wake up. */
    struct Env *previous = (next == prev) ? NULL : prev;

    spin_unlock(&env_lock);
    env_pop_tf(&next->env_tf, previous);
}
