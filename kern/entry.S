/* See COPYRIGHT for copyright information. */

#include <inc/mmu.h>
#include <inc/memlayout.h>

.code64

.text

.globl entry
entry:
    cli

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

.globl env_pop_tf
.type env_pop_tf, @function
env_pop_tf:
    movq %rdi, %rbx
    movq %rsi, %rbp

    movq 176(%rbx), %r12
    movq %r12, %rsp
    andq $-16, %rsp
    movq %rbp, %rdi
    call sched_after_switch

    movq 176(%rbx), %rsp
    subq $16, %rsp
    movq 152(%rbx), %rax
    movq %rax, 8(%rsp)
    movq 168(%rbx), %rax
    movq %rax, (%rsp)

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
    movq %rsp, %rdi
    movq 48(%rsp), %rsi
    leaq 56(%rsp), %rdx
    subq $8, %rsp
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
