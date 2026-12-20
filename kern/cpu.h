#ifndef JOS_KERN_CPU_H
#define JOS_KERN_CPU_H

#include <inc/types.h>
#include <inc/memlayout.h>
#include <inc/mmu.h>

/* Maximum number of CPUs this kernel can manage.  NCPU bounds both the
 * per-CPU array and the width of the affinity mask in struct Env. */
#define NCPU 8

/* Per-CPU idle stack.  A CPU runs its scheduler and idle loop on this stack
 * when no thread is running, so that a thread which became runnable on
 * another CPU can never race with the stack of the CPU that just left it. */
#define KERN_IDLE_STACK_SIZE (16 * PAGE_SIZE)

struct Env;

/* Per-CPU control block.  The first member MUST stay at offset 0: assembly
 * and cpu_self() use %gs:0 to obtain the current CPU's block. */
struct Cpu {
    struct Cpu *self; /* %gs:0 */
    uint32_t index;   /* dense index 0..ncpu-1 */
    uint32_t lapic_id;
    uint32_t online;  /* set by the CPU once it runs kernel C code */
    uint32_t ticks;   /* local APIC timer interrupts seen */
    struct Env *cur_env;
    uint32_t sched_cursor;
    uint32_t pad0;
    struct Taskstate tss;
    uint8_t idle_stack[KERN_IDLE_STACK_SIZE] __attribute__((aligned(16)));
};

extern struct Cpu cpus[NCPU];
/* Number of CPUs described by the firmware (including the BSP). */
extern uint32_t ncpu;
/* Number of CPUs that have completed kernel initialisation. */
extern uint32_t ncpu_online;

static inline struct Cpu *
cpu_self(void) {
    struct Cpu *c;
    asm volatile("movq %%gs:0, %0" : "=r"(c));
    return c;
}

static inline uint32_t
cpu_index(void) {
    return cpu_self()->index;
}

static inline uint32_t
cpu_id(void) {
    return cpu_self()->lapic_id;
}

/* Current environment of this CPU.  Unlike the old uniprocessor code this is
 * per CPU: two CPUs may run two different threads at the same time. */
#define curenv (cpu_self()->cur_env)

/* Mask of CPUs which currently exist. */
static inline uint32_t
cpu_present_mask(void) {
    if (ncpu >= 32) return 0xFFFFFFFFu;
    return (1u << ncpu) - 1u;
}

#endif /* !JOS_KERN_CPU_H */
