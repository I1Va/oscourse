/* SMP bootstrap: BSP/AP identification and application-processor startup. */
#ifndef JOS_KERN_SMP_H
#define JOS_KERN_SMP_H

#include <inc/types.h>

/* Initialise the CPU executing i386_init(): fill cpus[0], install its GS base
 * and count it as online.  Must run before any code touches curenv(). */
void cpu_bootstrap(void);

/* Copy the AP trampoline and start every AP listed in the MADT.  Returns when
 * all of them have either come online or timed out. */
void smp_boot_aps(void);

/* C entry point of an AP, called from the trampoline in 64-bit mode. */
_Noreturn void ap_entry(uint32_t index);

/* Halt this CPU forever (panic and shutdown paths). */
_Noreturn void smp_stop_this_cpu(void);

#endif /* !JOS_KERN_SMP_H */
