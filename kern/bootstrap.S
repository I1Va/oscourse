#include <inc/mmu.h>
#include <inc/memlayout.h>

.code64

# Normal x86-64 4-level translation looks like CR3->PML4->PDP->PD->PT
# We set the PTE_PS bit in PDEs (pgdir) to skip the last step.
#
# The bootstrap tables map the first 4 GiB of physical memory one-to-one and
# the kernel's high alias at KERN_BASE_ADDR.  Mapping the whole low 4 GiB is
# what makes ACPI tables, the local APIC and the AP trampoline reachable
# before the kernel has a real memory manager.
.set pml4,  pml4phys
.set pdpt1, pml4 + 1*PAGE_SIZE     # one-to-one 0..512 GiB
.set pdpt2, pml4 + 2*PAGE_SIZE     # kernel high half (512 GiB + 1 GiB)
.set pde1,  pml4 + 3*PAGE_SIZE     # huge pages for 0..1 GiB
.set pde2,  pml4 + 4*PAGE_SIZE     # huge pages for 1..2 GiB
.set pde3,  pml4 + 5*PAGE_SIZE     # huge pages for 2..3 GiB
.set pde4,  pml4 + 6*PAGE_SIZE     # huge pages for 3..4 GiB

# Should be less than 4096/8 * 11
#define PML_SIZE 5632

.text
.globl _head64
_head64:
    # Disable interrupts.
    cli

    # Save Loader_block pointer from Bootloader.c in r12
    movq %rcx, %r12

    # Build an early boot pml4 at pml4phys (physical = virtual for it)
    leaq pml4(%rip), %rdi
    xorl %eax, %eax
    movl $PML_SIZE, %ecx
    rep stosq

    # PML4[0] -> identity PDPT, PML4[1] -> high-half PDPT.
    leaq pml4(%rip), %rdi
    leaq (pdpt1 + (PTE_P | PTE_W))(%rip), %rax
    stosq
    leaq (pdpt2 + (PTE_P | PTE_W))(%rip), %rax
    stosq

    # Identity PDPT maps 0..4 GiB through four page directories.
    leaq pdpt1(%rip), %rdi
    leaq (pde1 + (PTE_P | PTE_W))(%rip), %rax
    stosq
    leaq (pde2 + (PTE_P | PTE_W))(%rip), %rax
    stosq
    leaq (pde3 + (PTE_P | PTE_W))(%rip), %rax
    stosq
    leaq (pde4 + (PTE_P | PTE_W))(%rip), %rax
    stosq

    # The kernel is linked at KERN_BASE_ADDR (512 GiB + 1 GiB), i.e. PML4[1],
    # PDPT[1].  It aliases the first GiB of physical memory.
    leaq (pdpt2 + 8)(%rip), %rdi
    leaq (pde1 + (PTE_P | PTE_W))(%rip), %rax
    stosq

    # Fill the four page directories with 2 MiB huge pages covering 0..4 GiB.
    leaq pde1(%rip), %rdi
    xorl %eax, %eax
    movl $(PTE_P | PTE_W | PTE_PS), %edx
    movl $2048, %ecx
1:
    movq %rdx, (%rdi)
    addq $HUGE_PAGE_SIZE, %rdx
    addq $8, %rdi
    decl %ecx
    jnz 1b

    # PCI/APIC MMIO must not be cached.  The local APIC lives at 0xFEE00000
    # and the IOAPIC at 0xFEC00000; both fall into the pde4 window.
    leaq pde4(%rip), %rdi
    movl $(PTE_P | PTE_W | PTE_PS | PTE_PCD | PTE_PWT), %edx
    movl $0xFEC00000, %eax
    orl %edx, %eax
    movq %rax, (2038 - 1536)*8(%rdi)
    movl $0xFEE00000, %eax
    orl %edx, %eax
    movq %rax, (2039 - 1536)*8(%rdi)

    # Update CR3 register
    leaq pml4(%rip), %rax
    movq %rax, %cr3

    # Transition to high mem entry code and pass LoadParams address
    movabs $entry, %rax
    movq %r12, %rcx
    jmpq *%rax

.data

.p2align PAGE_SHIFT
.globl pml4phys
pml4phys:
.space 11*PAGE_SIZE

.globl pdefreestart
.set pdefreestart, pde4 + PAGE_SIZE

.globl pdefreeend
.set pdefreeend, pml4phys + 11*PAGE_SIZE
