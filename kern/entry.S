/* See COPYRIGHT for copyright information. */

#include <inc/mmu.h>
#include <inc/memlayout.h>

.code64

.text

.globl entry
entry:
    # Interrupts must stay off until the BSP has an IDT and a TSS.
    cli

    # Set up the BSP boot stack.  APs get their stack from the trampoline.
    leaq bootstacktop(%rip), %rsp
    xor %ebp, %ebp

    # Save LoadParams in uefi_lp.
    movq %rcx, uefi_lp(%rip)

    # Invoke C code
    call i386_init
    # Should never reach this place
1:  cli
    hlt
    jmp 1b

#ifdef CONFIG_KSPACE

/* Resume the saved Trapframe of `next` (rdi) after making `prev` (rsi)
 * runnable from the new stack.  See kern/sched.c for the protocol. */
.globl env_pop_tf
.type env_pop_tf, @function
env_pop_tf:
    movq %rdi, %rbx        # tf
    movq %rsi, %rbp        # prev

    # Switch to the new thread's stack first.  sched_after_switch() runs on it;
    # the region below tf_rsp is dead (the thread's live registers are in tf).
    # A thread preempted inside a leaf function may legally have rsp % 8 == 4
    # (Clang uses sub rsp,4 for a lone 32-bit local), so align the C call
    # explicitly and restore the exact tf_rsp afterwards.
    movq 176(%rbx), %r12
    movq %r12, %rsp
    andq $-16, %rsp
    movq %rbp, %rdi
    call sched_after_switch

    # Build the return frame on the new stack:
    #   [flags][return address] with rsp pointing at flags.
    movq 176(%rbx), %rsp
    subq $16, %rsp
    movq 152(%rbx), %rax   # tf_rip
    movq %rax, 8(%rsp)
    movq 168(%rbx), %rax   # tf_rflags
    movq %rax, (%rsp)

    # Restore general registers.  rbx must be last because it holds `tf`.
    movq 0(%rbx), %r15
    movq 8(%rbx), %r14
    movq 16(%rbx), %r13
    movq 24(%rbx), %r12
    movq 32(%rbx), %r11
    movq 40(%rbx), %r10
    movq 48(%rbx), %r9
    movq 56(%rbx), %r8
    movq 64(%rbx), %rsi
    movq 72(%rbx), %rdi
    movq 80(%rbx), %rbp
    movq 88(%rbx), %rdx
    movq 96(%rbx), %rcx
    movq 112(%rbx), %rax
    movq 104(%rbx), %rbx

    popfq
    ret

/* void sys_yield(void)
 *
 * Save the callee-saved registers and the caller's return address/stack
 * pointer, then let C build curenv->env_tf and schedule.  When this thread is
 * resumed, env_pop_tf() returns directly to the instruction after the call to
 * sys_yield().
 */
.globl sys_yield
.type sys_yield, @function
sys_yield:
    cli
    pushq %rbx
    pushq %rbp
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, %rdi          # saved callee-saved block
    movq 48(%rsp), %rsi      # return address
    leaq 56(%rsp), %rdx      # caller's rsp after the call
    subq $8, %rsp            # 16-byte alignment at the call instruction
    call csys_yield

1:  cli
    hlt
    jmp 1b

.globl sys_exit
.type sys_exit, @function
sys_exit:
    cli
    subq $8, %rsp
    call csys_exit

1:  cli
    hlt
    jmp 1b

#endif

.data

# Allocate the BSP boot stack forcing page alignment.
.p2align PAGE_SHIFT
.globl bootstack
bootstack:
.space KERN_STACK_SIZE
.globl bootstacktop
bootstacktop:

# pagefault needs its own stack
.globl pfstack
pfstack:
.space KERN_PF_STACK_SIZE
.globl pfstacktop
pfstacktop:

# Provide storage for loader parameters.
.globl uefi_lp
uefi_lp:
.quad 0
