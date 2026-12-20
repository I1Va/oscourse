/* Trap entry stubs.
 *
 * Every stub normalizes the stack to
 *
 *     [vector][error][rip][cs][rflags]          (top to bottom)
 *
 * and then jumps to isr_common, which saves the general registers and calls
 * trap_entry().  trap_entry() builds a struct Trapframe in C; doing the frame
 * construction in C keeps the offsets in one place and avoids the fragile
 * "pop the hardware frame into globals" approach used by the uniprocessor
 * code (those globals cannot be shared by several CPUs).
 */

#include <inc/mmu.h>
#include <inc/memlayout.h>
#include <inc/trap.h>
#include <kern/macro.h>

.code64
.text

/* Exceptions 8, 10-14, 17, 21, 29 and 30 push an error code. */
.macro ISR_NOERR num
.globl isr\num
.type isr\num, @function
isr\num:
    pushq $0
    pushq $\num
    jmp isr_common
.endm

.macro ISR_ERR num
.globl isr\num
.type isr\num, @function
isr\num:
    pushq $\num
    jmp isr_common
.endm

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

/* Local APIC vectors. */
.globl isr_timer
.type isr_timer, @function
isr_timer:
    pushq $0
    pushq $T_LAPIC_TIMER
    jmp isr_common

.globl isr_resched
.type isr_resched, @function
isr_resched:
    pushq $0
    pushq $T_LAPIC_RESCHED
    jmp isr_common

.globl isr_spurious
.type isr_spurious, @function
isr_spurious:
    pushq $0
    /* A register-clobbering push would corrupt the saved register set: the
     * interrupted thread would resume with that register value.  Push the
     * vector from memory instead. */
    pushq isr_spurious_vector(%rip)
    jmp isr_common

isr_common:
    /* Save all general registers; the layout matches struct PushRegs. */
    PUSHA

    /* The normalization above leaves:
     *   120(%rsp) trapno, 128(%rsp) error, 136(%rsp) rip,
     *   144(%rsp) cs, 152(%rsp) rflags, 160(%rsp) rsp before the interrupt. */
    movq %rsp, %rdi
    movq 120(%rsp), %rsi
    movq 128(%rsp), %rdx
    movq 136(%rsp), %rcx
    movq 144(%rsp), %r8
    movq 152(%rsp), %r9
    movq 160(%rsp), %rax

    /* Align RSP for the C call: the interrupted thread may legally have an
     * rsp that is only 4-byte aligned inside a leaf function (Clang allocates
     * a lone 32-bit local with sub rsp,4).  The saved frame lives above this
     * point and trap_entry never returns, so moving RSP down is safe. */
    andq $-16, %rsp
    subq $8, %rsp
    pushq %rax
    call trap_entry

    /* trap_entry never returns; a halted loop is a safe fallback. */
1:
    cli
    hlt
    jmp 1b

.section .rodata
.align 8
isr_spurious_vector:
    .quad T_LAPIC_SPURIOUS
.align 8
.globl isr_stub_table
isr_stub_table:
    .quad isr0, isr1, isr2, isr3, isr4, isr5, isr6, isr7
    .quad isr8, isr9, isr10, isr11, isr12, isr13, isr14, isr15
    .quad isr16, isr17, isr18, isr19, isr20, isr21, isr22, isr23
    .quad isr24, isr25, isr26, isr27, isr28, isr29, isr30, isr31
