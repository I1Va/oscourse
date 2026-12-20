#ifndef JOS_KERN_LAPIC_H
#define JOS_KERN_LAPIC_H

#include <inc/types.h>
#include <inc/trap.h>

#define LAPIC_TIMER_VECTOR    T_LAPIC_TIMER
#define LAPIC_RESCHED_VECTOR  T_LAPIC_RESCHED
#define LAPIC_SPURIOUS_VECTOR T_LAPIC_SPURIOUS

void lapic_init_bsp(void);

void lapic_init_ap(void);

void lapic_eoi(void);
uint32_t lapic_id(void);

void lapic_send_ipi(uint32_t apic_id, uint8_t vector);
void lapic_send_ipi_all_but_self(uint8_t vector);
void lapic_send_init(uint32_t apic_id);
void lapic_send_sipi(uint32_t apic_id, uint8_t vector);

void pit_udelay(uint32_t usec);

extern uint32_t lapic_timer_hz;
extern uint32_t lapic_timer_period;

#endif
