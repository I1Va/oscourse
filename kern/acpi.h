/* Minimal ACPI parsing for SMP bring-up.
 *
 * The kernel does not need a full ACPI implementation: it only needs the
 * Multiprocessor Configuration Table (MADT) to learn which local APIC IDs are
 * present and where the local APIC registers live.  The tables are read
 * through the bootstrap identity mapping (first 4 GiB).
 */
#ifndef JOS_KERN_ACPI_H
#define JOS_KERN_ACPI_H

#include <inc/types.h>
#include <kern/cpu.h>

/* Local APIC IDs of the CPUs discovered by the firmware, with the BSP first. */
extern uint32_t acpi_lapic_ids[NCPU];
extern uint32_t acpi_ncpu;
extern uint32_t acpi_lapic_base;

/* Returns 0 on success, -1 if no usable MADT was found.  On failure the
 * globals describe a single-CPU system (the BSP). */
int acpi_init(void);

/* The local APIC ID of the CPU executing this function (CPUID leaf 1). */
uint32_t acpi_cpuid_apic_id(void);

#endif /* !JOS_KERN_ACPI_H */
