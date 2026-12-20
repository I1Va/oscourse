/* Interrupt/exception handling for SMP.
 *
 * The kernel uses one shared IDT and one shared GDT.  Each CPU owns a TSS
 * descriptor and a TSS; the rest of the architecture state that used to be
 * global (current environment, timer counters) lives in struct Cpu.
 */
#ifndef JOS_KERN_TRAP_H
#define JOS_KERN_TRAP_H
#ifndef JOS_KERNEL
#error "This is a JOS kernel header; user programs should not #include it"
#endif

#include <inc/trap.h>
#include <inc/mmu.h>

void trap_init(void);
void trap_init_percpu(void);
void print_trapframe(struct Trapframe *tf);
void print_regs(struct PushRegs *regs);

/* Called from the assembly stubs with the saved register block and the
 * architectural interrupt frame fields.  Never returns. */
_Noreturn void trap_entry(struct PushRegs *regs, uint64_t trapno, uint64_t err,
                          uint64_t rip, uint64_t cs, uint64_t rflags,
                          uint64_t rsp);

extern struct Gatedesc idt[256];
extern struct Pseudodesc idt_pd;

#endif /* !JOS_KERN_TRAP_H */
