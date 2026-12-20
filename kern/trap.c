#include <inc/assert.h>
#include <inc/memlayout.h>
#include <inc/stdio.h>
#include <inc/string.h>
#include <inc/trap.h>
#include <inc/x86.h>

#include <kern/console.h>
#include <kern/cpu.h>
#include <kern/env.h>
#include <kern/lapic.h>
#include <kern/monitor.h>
#include <kern/sched.h>
#include <kern/smp.h>
#include <kern/trap.h>

/* One GDT for the whole machine.  The first seven entries are fixed; entries
 * after GD_TSS0 are two-descriptor TSS slots, one per CPU. */
struct Segdesc32 gdt[2 * NCPU + 7] = {
        /* 0x00 - unused (always faults) */
        SEG_NULL,
        /* 0x08 - kernel code */
        [GD_KT >> 3] = SEG64(STA_X | STA_R, 0x0, 0xFFFFFFFF, 0),
        /* 0x10 - kernel data */
        [GD_KD >> 3] = SEG64(STA_W, 0x0, 0xFFFFFFFF, 0),
        /* 0x18 - kernel code, 32-bit compatibility (AP trampoline) */
        [GD_KT32 >> 3] = SEG32(STA_X | STA_R, 0x0, 0xFFFFFFFF, 0),
        /* 0x20 - kernel data, 32-bit compatibility */
        [GD_KD32 >> 3] = SEG32(STA_W, 0x0, 0xFFFFFFFF, 0),
        /* 0x28 - user code */
        [GD_UT >> 3] = SEG64(STA_X | STA_R, 0x0, 0xFFFFFFFF, 3),
        /* 0x30 - user data */
        [GD_UD >> 3] = SEG64(STA_W, 0x0, 0xFFFFFFFF, 3),
        /* 0x38 - first per-CPU TSS, initialised in trap_init_percpu() */
        [GD_TSS0 >> 3] = SEG_NULL,
        [(GD_TSS0 >> 3) + 1] = SEG_NULL,
};

struct Pseudodesc gdt_pd = {sizeof(gdt) - 1, (uint64_t)gdt};

/* Interrupt descriptor table.  Shared by all CPUs; each CPU loads it with
 * lidt in trap_init_percpu(). */
struct Gatedesc idt[256] = {{0}};
struct Pseudodesc idt_pd = {sizeof(idt) - 1, (uint64_t)idt};

extern uintptr_t isr_stub_table[32];
extern char isr_timer[], isr_resched[], isr_spurious[];

static const char *
trapname(int trapno) {
    static const char *const excnames[] = {
            "Divide error",
            "Debug",
            "Non-Maskable Interrupt",
            "Breakpoint",
            "Overflow",
            "BOUND Range Exceeded",
            "Invalid Opcode",
            "Device Not Available",
            "Double Fault",
            "Coprocessor Segment Overrun",
            "Invalid TSS",
            "Segment Not Present",
            "Stack Fault",
            "General Protection",
            "Page Fault",
            "(unknown trap)",
            "x87 FPU Floating-Point Error",
            "Alignment Check",
            "Machine-Check",
            "SIMD Floating-Point Exception"};
    if (trapno < (int)(sizeof(excnames) / sizeof(excnames[0]))) return excnames[trapno];
    if (trapno == T_SYSCALL) return "System call";
    if (trapno == T_LAPIC_TIMER) return "LAPIC timer";
    if (trapno == T_LAPIC_RESCHED) return "LAPIC reschedule IPI";
    if (trapno == T_LAPIC_SPURIOUS) return "LAPIC spurious interrupt";
    return "(unknown trap)";
}

void
trap_init(void) {
    for (int i = 0; i < 32; i++)
        idt[i] = GATE(0, GD_KT, isr_stub_table[i], 0);

    idt[T_LAPIC_TIMER] = GATE(0, GD_KT, (uint64_t)(uintptr_t)isr_timer, 0);
    idt[T_LAPIC_RESCHED] = GATE(0, GD_KT, (uint64_t)(uintptr_t)isr_resched, 0);
    idt[T_LAPIC_SPURIOUS] = GATE(0, GD_KT, (uint64_t)(uintptr_t)isr_spurious, 0);

    /* The BSP has already installed its GS base in cpu_bootstrap(). */
    trap_init_percpu();
}

void
trap_init_percpu(void) {
    struct Cpu *cpu = cpu_self();

    lgdt(&gdt_pd);

    /* Reload the data segment registers from the new GDT and reload CS with a
     * far return.  GS is deliberately left alone: its base lives in the
     * IA32_GS_BASE MSR and must survive this reload. */
    asm volatile(
            "movw %%ax,%%ds\n\t"
            "movw %%ax,%%es\n\t"
            "movw %%ax,%%ss\n\t"
            "xorl %%eax,%%eax\n\t"
            "lldt %%ax\n\t"
            "pushq %%rcx\n\t"
            "movabs $1f,%%rax\n\t"
            "pushq %%rax\n\t"
            "lretq\n"
            "1:\n" ::"a"(GD_KD),
            "c"(GD_KT)
            : "cc", "memory");

    /* The kernel never leaves ring 0 in KSPACE mode, so rsp0 is only a
     * conventional value; IST entries stay zero (no IST gates are used). */
    cpu->tss.ts_rsp0 = KERN_STACK_TOP;
    cpu->tss.ts_ist1 = 0;
    cpu->tss.ts_ist2 = 0;
    cpu->tss.ts_iomb = sizeof(struct Taskstate);

    uint16_t selector = (uint16_t)(GD_TSS0 + 16 * cpu->index);
    *(volatile struct Segdesc64 *)&gdt[selector >> 3] =
            SEG64_TSS(STS_T64A, (uint64_t)(uintptr_t)&cpu->tss,
                      sizeof(struct Taskstate) - 1, 0);
    ltr(selector);

    lidt(&idt_pd);
}

void
print_regs(struct PushRegs *regs) {
    cprintf("  r15  0x%016lx\n", (unsigned long)regs->reg_r15);
    cprintf("  r14  0x%016lx\n", (unsigned long)regs->reg_r14);
    cprintf("  r13  0x%016lx\n", (unsigned long)regs->reg_r13);
    cprintf("  r12  0x%016lx\n", (unsigned long)regs->reg_r12);
    cprintf("  r11  0x%016lx\n", (unsigned long)regs->reg_r11);
    cprintf("  r10  0x%016lx\n", (unsigned long)regs->reg_r10);
    cprintf("  r9   0x%016lx\n", (unsigned long)regs->reg_r9);
    cprintf("  r8   0x%016lx\n", (unsigned long)regs->reg_r8);
    cprintf("  rdi  0x%016lx\n", (unsigned long)regs->reg_rdi);
    cprintf("  rsi  0x%016lx\n", (unsigned long)regs->reg_rsi);
    cprintf("  rbp  0x%016lx\n", (unsigned long)regs->reg_rbp);
    cprintf("  rdx  0x%016lx\n", (unsigned long)regs->reg_rdx);
    cprintf("  rcx  0x%016lx\n", (unsigned long)regs->reg_rcx);
    cprintf("  rbx  0x%016lx\n", (unsigned long)regs->reg_rbx);
    cprintf("  rax  0x%016lx\n", (unsigned long)regs->reg_rax);
}

void
print_trapframe(struct Trapframe *tf) {
    cprintf("TRAP frame at %p on CPU %u\n", tf, cpu_index());
    print_regs(&tf->tf_regs);
    cprintf("  es   0x----%04x\n", tf->tf_es);
    cprintf("  ds   0x----%04x\n", tf->tf_ds);
    cprintf("  trap 0x%08lx %s\n", (unsigned long)tf->tf_trapno,
            trapname((int)tf->tf_trapno));
    cprintf("  err  0x%08lx\n", (unsigned long)tf->tf_err);
    cprintf("  rip  0x%016lx\n", (unsigned long)tf->tf_rip);
    cprintf("  cs   0x----%04x\n", tf->tf_cs);
    cprintf("  flag 0x%08lx\n", (unsigned long)tf->tf_rflags);
    cprintf("  rsp  0x%016lx\n", (unsigned long)tf->tf_rsp);
    cprintf("  ss   0x----%04x\n", tf->tf_ss);
}

_Noreturn static void
trap_dispatch(struct Trapframe *tf) {
    switch (tf->tf_trapno) {
    case T_LAPIC_TIMER:
        cpu_self()->ticks++;
        lapic_eoi();
        break;
    case T_LAPIC_RESCHED:
        lapic_eoi();
        break;
    case T_LAPIC_SPURIOUS:
        /* No EOI for a spurious interrupt.  Preempt anyway: the trap frame is
         * valid and the scheduler may have work to do. */
        break;
    default:
        print_trapframe(tf);
        panic("unhandled trap %lu (%s) in kernel mode", (unsigned long)tf->tf_trapno,
              trapname((int)tf->tf_trapno));
    }

    /* In the kernel, an unhandled trap is fatal.  panic() also stops other
     * CPUs the next time they take an interrupt. */
    if (curenv) curenv->env_tf = *tf;
    sched_yield();
}

_Noreturn void
trap_entry(struct PushRegs *regs, uint64_t trapno, uint64_t err, uint64_t rip,
           uint64_t cs, uint64_t rflags, uint64_t rsp) {
    extern const char *panicstr;

    if (panicstr) smp_stop_this_cpu();

    /* A trap from a thread must land on that thread's private stack.  This
     * catches a corrupted RSP before the handler itself faults and resets the
     * machine. */
    if (curenv) {
        uintptr_t top = env_stack_top(curenv->env_id);
        uintptr_t bottom = top - PROG_STACK_SIZE;
        if (rsp < bottom || rsp > top)
            panic("trap on CPU %u: env %08x rsp %p rip %p outside stack [%p,%p], "
                  "trap %lu",
                  cpu_index(), curenv->env_id, (void *)rsp, (void *)rip,
                  (void *)bottom, (void *)top, (unsigned long)trapno);
    }

    struct Trapframe tf;

    tf.tf_regs = *regs;
    tf.tf_es = GD_KD;
    tf.tf_ds = GD_KD;
    tf.tf_trapno = trapno;
    tf.tf_err = err;
    tf.tf_rip = rip;
    tf.tf_cs = cs;
    tf.tf_rflags = rflags;
    tf.tf_rsp = rsp;
    tf.tf_ss = GD_KD;

    trap_dispatch(&tf);
}
