#include <inc/mmu.h>
#include <inc/memlayout.h>

.code64

# Normal x86-64 4-level translation looks like CR3->PML4->PDP->PD->PT
.set pml4,  pml4phys
.set pdpt1, pml4 + 1*PAGE_SIZE
.set pdpt2, pml4 + 2*PAGE_SIZE
.set pde1,  pml4 + 3*PAGE_SIZE
.set pde2,  pml4 + 4*PAGE_SIZE
.set pde3,  pml4 + 5*PAGE_SIZE
.set pde4,  pml4 + 6*PAGE_SIZE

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

    leaq pml4(%rip), %rdi
    leaq (pdpt1 + (PTE_P | PTE_W))(%rip), %rax
    stosq
    leaq (pdpt2 + (PTE_P | PTE_W))(%rip), %rax
    stosq

    leaq pdpt1(%rip), %rdi
    leaq (pde1 + (PTE_P | PTE_W))(%rip), %rax
    stosq
    leaq (pde2 + (PTE_P | PTE_W))(%rip), %rax
    stosq
    leaq (pde3 + (PTE_P | PTE_W))(%rip), %rax
    stosq
    leaq (pde4 + (PTE_P | PTE_W))(%rip), %rax
    stosq

    leaq (pdpt2 + 8)(%rip), %rdi
    leaq (pde1 + (PTE_P | PTE_W))(%rip), %rax
    stosq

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
