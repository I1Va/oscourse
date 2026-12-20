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

_Noreturn void trap_entry(struct PushRegs *regs, uint64_t trapno, uint64_t err,
                          uint64_t rip, uint64_t cs, uint64_t rflags,
                          uint64_t rsp);

extern struct Gatedesc idt[256];
extern struct Pseudodesc idt_pd;

#endif
