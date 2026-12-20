#ifndef JOS_KERN_SMP_H
#define JOS_KERN_SMP_H

#include <inc/types.h>

void cpu_bootstrap(void);

void smp_boot_aps(void);

_Noreturn void ap_entry(uint32_t index);

_Noreturn void smp_stop_this_cpu(void);

#endif
