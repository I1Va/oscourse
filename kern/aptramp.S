/* Application-processor startup trampoline.
 *
 * The BSP copies this section verbatim to AP_TRAMPOLINE_ADDR (0x7000) and
 * starts each AP with INIT/SIPI.  The layout inside the page is fixed:
 *
 *   0x000  16-bit reset entry (SIPI vector 7 lands here)
 *   0x100  32-bit code: protected mode, PAE, paging, long mode
 *   0x180  64-bit code: set up the AP stack and call ap_entry()
 *   0xF00  parameter block (pml4 physical address, stack top, CPU index)
 *   0xF20  temporary flat GDT used before the kernel GDT is loaded
 *   0xF50  GDT pseudo-descriptor for the temporary GDT
 *
 * The 16- and 32-bit parts use absolute low addresses because they run before
 * paging has a high-half mapping.  The 64-bit part uses absolute memory
 * operands (not RIP-relative ones) for the same reason: this section is linked
 * in the kernel's high half but executed from its low identity alias.
 */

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

    # Load the temporary flat GDT (base 0, 4 GiB limit).
    lgdtl AP_TRAMPOLINE_ADDR + 0xF50

    movl %cr0, %eax
    orl $0x1, %eax          # CR0.PE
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

    # CR4.PAE is required before entering long mode.
    movl %cr4, %eax
    orl $0x20, %eax
    movl %eax, %cr4

    # Use the kernel's bootstrap page tables.  Physical memory below 4 GiB is
    # identity mapped and the kernel is also mapped in its high half.
    movl AP_TRAMPOLINE_ADDR + 0xF00, %eax
    movl %eax, %cr3

    # EFER.LME
    movl $0xC0000080, %ecx
    rdmsr
    orl $0x100, %eax
    wrmsr

    # CR0.PG | CR0.PE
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

    # Absolute low-memory operands: see the comment at the top of the file.
    movq AP_TRAMPOLINE_ADDR + 0xF08, %rsp
    movl AP_TRAMPOLINE_ADDR + 0xF10, %edi
    movabs $ap_entry, %rax
    call *%rax

1:
    hlt
    jmp 1b

    .org 0xF00
ap_params:
    .quad 0                 # 0xF00: physical address of pml4phys
    .quad 0                 # 0xF08: virtual address of the AP stack top
    .long 0                 # 0xF10: CPU index of this AP
    .long 0                 # 0xF14: reserved

    .org 0xF20
ap_gdt:
    .quad 0x0000000000000000 # 0x00 null
    .quad 0x00CF9A000000FFFF # 0x08 32-bit code, base 0, limit 4 GiB
    .quad 0x00CF92000000FFFF # 0x10 32-bit data
    .quad 0x00AF9A000000FFFF # 0x18 64-bit code
    .quad 0x00CF92000000FFFF # 0x20 data (D/B ignored in long mode)

    .org 0xF50
ap_gdt_desc:
    .word 5*8 - 1
    .long AP_TRAMPOLINE_ADDR + 0xF20

    .org 0xF60
.globl __ap_tramp_end
__ap_tramp_end:
