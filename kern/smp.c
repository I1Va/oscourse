#include <inc/assert.h>
#include <inc/memlayout.h>
#include <inc/stdio.h>
#include <inc/string.h>
#include <inc/x86.h>

#include <kern/acpi.h>
#include <kern/cpu.h>
#include <kern/lapic.h>
#include <kern/sched.h>
#include <kern/smp.h>
#include <kern/trap.h>

#define IA32_GS_BASE 0xC0000101u

/* Fixed layout of the parameter block inside the trampoline page; it must
 * match the .org directives in aptramp.S. */
struct ApBootParams {
    uint64_t pml4_phys; /* 0xF00 */
    uint64_t stack_top; /* 0xF08 */
    uint32_t index;     /* 0xF10 */
    uint32_t reserved;  /* 0xF14 */
};

#define AP_PARAMS_ADDR (AP_TRAMPOLINE_ADDR + 0xF00)

/* Per-CPU state shared by the scheduler, trap handler and monitor. */
struct Cpu cpus[NCPU];
uint32_t ncpu;
uint32_t ncpu_online;

_Static_assert(sizeof(struct ApBootParams) == 24, "trampoline parameter layout");
_Static_assert(offsetof(struct ApBootParams, pml4_phys) == 0x00, "pml4 offset");
_Static_assert(offsetof(struct ApBootParams, stack_top) == 0x08, "stack offset");
_Static_assert(offsetof(struct ApBootParams, index) == 0x10, "index offset");

extern char __ap_tramp_start[], __ap_tramp_end[];
extern char pml4phys[];

void
cpu_bootstrap(void) {
    struct Cpu *cpu = &cpus[0];

    cpu->self = cpu;
    cpu->index = 0;
    cpu->lapic_id = acpi_lapic_ids[0];
    cpu->online = 1;
    cpu->cur_env = NULL;
    cpu->sched_cursor = 0;
    ncpu_online = 1;

    /* %gs:0 is the only fast per-CPU pointer in this kernel. */
    wrmsr(IA32_GS_BASE, (uint64_t)(uintptr_t)cpu);
    cprintf("SMP: BSP CPU 0, APIC ID %u\n", cpu->lapic_id);
}

_Noreturn void
smp_stop_this_cpu(void) {
    cli();
    for (;;) asm volatile("hlt");
}

_Noreturn void
ap_entry(uint32_t index) {
    if (index == 0 || index >= NCPU || index >= ncpu)
        panic("ap_entry: bad CPU index %u", index);

    struct Cpu *cpu = &cpus[index];
    cpu->self = cpu;
    cpu->index = index;
    cpu->lapic_id = acpi_lapic_ids[index];
    cpu->cur_env = NULL;
    cpu->sched_cursor = 0;

    wrmsr(IA32_GS_BASE, (uint64_t)(uintptr_t)cpu);

    trap_init_percpu();
    lapic_init_ap();

    uint32_t hw_id = lapic_id();
    if (hw_id != cpu->lapic_id)
        panic("CPU %u: MADT APIC ID %u, hardware %u", index, cpu->lapic_id, hw_id);

    cpu->online = 1;
    atomic_add32(&ncpu_online, 1);
    cprintf("SMP: CPU %u online (APIC ID %u)\n", index, cpu->lapic_id);

    sched_yield();
}

static bool
smp_wait_online(struct Cpu *cpu, uint32_t timeout_ms) {
    for (uint32_t waited = 0; waited < timeout_ms; waited += 10) {
        if (__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE)) return true;
        pit_udelay(10000);
    }
    return __atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE) != 0;
}

void
smp_boot_aps(void) {
    if (ncpu <= 1) {
        cprintf("SMP: single CPU, no APs to start\n");
        return;
    }

    /* The trampoline is position-dependent: it is written for the low
     * identity address AP_TRAMPOLINE_ADDR and copied there verbatim. */
    memset((void *)(uintptr_t)AP_TRAMPOLINE_ADDR, 0, AP_TRAMPOLINE_SIZE);
    size_t tramp_size = (size_t)(__ap_tramp_end - __ap_tramp_start);
    assert(tramp_size <= AP_TRAMPOLINE_SIZE);
    memcpy((void *)(uintptr_t)AP_TRAMPOLINE_ADDR, __ap_tramp_start, tramp_size);

    struct ApBootParams *params = (struct ApBootParams *)(uintptr_t)AP_PARAMS_ADDR;

    for (uint32_t i = 1; i < ncpu; i++) {
        struct Cpu *cpu = &cpus[i];
        cpu->index = i;
        cpu->lapic_id = acpi_lapic_ids[i];
        cpu->online = 0;

        params->pml4_phys = (uint64_t)(uintptr_t)pml4phys;
        params->stack_top =
                (uint64_t)(uintptr_t)(cpu->idle_stack + sizeof(cpu->idle_stack));
        params->index = i;
        params->reserved = 0;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);

        cprintf("SMP: starting CPU %u (APIC ID %u)\n", i, cpu->lapic_id);

        lapic_send_init(cpu->lapic_id);
        pit_udelay(10000);
        lapic_send_sipi(cpu->lapic_id, AP_TRAMPOLINE_VECTOR);
        pit_udelay(200);
        lapic_send_sipi(cpu->lapic_id, AP_TRAMPOLINE_VECTOR);

        if (!smp_wait_online(cpu, 200))
            cprintf("SMP: CPU %u (APIC ID %u) failed to start\n", i, cpu->lapic_id);
    }

    cprintf("SMP: %u/%u CPUs online\n", ncpu_online, ncpu);
}
