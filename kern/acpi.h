#ifndef JOS_KERN_ACPI_H
#define JOS_KERN_ACPI_H

#include <inc/types.h>
#include <kern/cpu.h>

extern uint32_t acpi_lapic_ids[NCPU];
extern uint32_t acpi_ncpu;
extern uint32_t acpi_lapic_base;

int acpi_init(void);

uint32_t acpi_cpuid_apic_id(void);

#endif
