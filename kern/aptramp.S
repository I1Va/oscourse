#include <inc/memlayout.h>

.section .ap_tramp, "ax", @progbits
.code16
.globl __ap_tramp_start
__ap_tramp_start:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss

    lgdtl AP_TRAMPOLINE_ADDR + 0xF50

    movl %cr0, %eax
    orl $0x1, %eax
    movl %eax, %cr0
    ljmpl $0x08, $AP_TRAMPOLINE_ADDR + 0x100

    .org 0x100
.code32
ap_tramp32:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw %ax, %fs
    movw %ax, %gs

    movl %cr4, %eax
    orl $0x20, %eax
    movl %eax, %cr4

    movl AP_TRAMPOLINE_ADDR + 0xF00, %eax
    movl %eax, %cr3

    movl $0xC0000080, %ecx
    rdmsr
    orl $0x100, %eax
    wrmsr

    movl %cr0, %eax
    orl $0x80000001, %eax
    movl %eax, %cr0

    ljmpl $0x18, $AP_TRAMPOLINE_ADDR + 0x180

    .org 0x180
.code64
ap_tramp64:
    movw $0x20, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw %ax, %fs
    movw %ax, %gs

    movq AP_TRAMPOLINE_ADDR + 0xF08, %rsp
    movl AP_TRAMPOLINE_ADDR + 0xF10, %edi
    movabs $ap_entry, %rax
    call *%rax

1:
    hlt
    jmp 1b

    .org 0xF00
ap_params:
    .quad 0
    .quad 0
    .long 0
    .long 0

    .org 0xF20
ap_gdt:
    .quad 0x0000000000000000
    .quad 0x00CF9A000000FFFF
    .quad 0x00CF92000000FFFF
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF

    .org 0xF50
ap_gdt_desc:
    .word 5*8 - 1
    .long AP_TRAMPOLINE_ADDR + 0xF20

    .org 0xF60
.globl __ap_tramp_end
__ap_tramp_end:
