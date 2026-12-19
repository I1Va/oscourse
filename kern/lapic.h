/* Local APIC and PIT: per-CPU timer interrupts, IPIs and AP startup IPIs. */
#ifndef JOS_KERN_LAPIC_H
#define JOS_KERN_LAPIC_H

#include <inc/types.h>
#include <inc/trap.h>

/* IDT vectors used by the local APIC (kept in inc/trap.h so that the
 * assembly trap stubs can use the same names). */
#define LAPIC_TIMER_VECTOR    T_LAPIC_TIMER
#define LAPIC_RESCHED_VECTOR  T_LAPIC_RESCHED
#define LAPIC_SPURIOUS_VECTOR T_LAPIC_SPURIOUS

/* Prepare the BSP: map the local APIC, enable it, calibrate the timer against
 * the PIT and arm the periodic timer.  Must be called after trap_init(). */
void lapic_init_bsp(void);

/* Prepare an application processor.  Uses the timer period calibrated by the
 * BSP and arms its own periodic timer. */
void lapic_init_ap(void);

void lapic_eoi(void);
uint32_t lapic_id(void);

void lapic_send_ipi(uint32_t apic_id, uint8_t vector);
void lapic_send_ipi_all_but_self(uint8_t vector);
void lapic_send_init(uint32_t apic_id);
void lapic_send_sipi(uint32_t apic_id, uint8_t vector);

/* PIT channel 2 busy-wait delay (microseconds). */
void pit_udelay(uint32_t usec);

extern uint32_t lapic_timer_hz;
extern uint32_t lapic_timer_period;

#endif /* !JOS_KERN_LAPIC_H */
