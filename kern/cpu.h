#ifndef JOS_KERN_CPU_H
#define JOS_KERN_CPU_H

#include <inc/types.h>
#include <inc/memlayout.h>
#include <inc/mmu.h>

#define NCPU 8

#define KERN_IDLE_STACK_SIZE (16 * PAGE_SIZE)

struct Env;

struct Cpu {
    struct Cpu *self;
    uint32_t index;
    uint32_t lapic_id;
    uint32_t online;
    uint32_t ticks;
    struct Env *cur_env;
    uint32_t sched_cursor;
    uint32_t pad0;
    struct Taskstate tss;
    uint8_t idle_stack[KERN_IDLE_STACK_SIZE] __attribute__((aligned(16)));
};

extern struct Cpu cpus[NCPU];
extern uint32_t ncpu;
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

#define curenv (cpu_self()->cur_env)

static inline uint32_t
cpu_present_mask(void) {
    if (ncpu >= 32) return 0xFFFFFFFFu;
    return (1u << ncpu) - 1u;
}

#endif
