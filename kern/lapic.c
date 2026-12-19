#include <inc/assert.h>
#include <inc/stdio.h>
#include <inc/x86.h>

#include <kern/acpi.h>
#include <kern/cpu.h>
#include <kern/lapic.h>

#define LAPIC_ID          0x020
#define LAPIC_TPR         0x080
#define LAPIC_EOI         0x0B0
#define LAPIC_LDR         0x0D0
#define LAPIC_DFR         0x0E0
#define LAPIC_SVR         0x0F0
#define LAPIC_ICR_LO      0x300
#define LAPIC_ICR_HI      0x310
#define LAPIC_LVT_TIMER   0x320
#define LAPIC_LVT_THERMAL 0x330
#define LAPIC_LVT_PERF    0x340
#define LAPIC_LVT_LINT0   0x350
#define LAPIC_LVT_LINT1   0x360
#define LAPIC_LVT_ERROR   0x370
#define LAPIC_TIMER_INIT  0x380
#define LAPIC_TIMER_CUR   0x390
#define LAPIC_TIMER_DCR   0x3E0

#define LAPIC_SVR_ENABLE       0x100
#define LAPIC_LVT_MASKED       0x10000
#define LAPIC_LVT_PERIODIC     0x20000
#define LAPIC_DCR_DIV16        0x03
#define LAPIC_ICR_IDLE         0x1000
#define LAPIC_ICR_INIT         0x4500 /* delivery mode INIT, level assert */
#define LAPIC_ICR_STARTUP      0x600  /* delivery mode SIPI */
#define LAPIC_ICR_ALL_BUT_SELF 0xC0000

#define PIC1_DATA 0x21
#define PIC2_DATA 0xA1

#define PIT_CMD       0x43
#define PIT_CH2       0x42
#define PIT_PORT_61   0x61
#define PIT_FREQUENCY 1193182u

uint32_t lapic_timer_hz;
uint32_t lapic_timer_period;

static volatile uint32_t *lapic_mmio;

static inline uint32_t
lapic_read(uint32_t reg) {
    return lapic_mmio[reg / 4];
}

static inline void
lapic_write(uint32_t reg, uint32_t value) {
    lapic_mmio[reg / 4] = value;
}

static void
lapic_map(void) {
    uintptr_t base = acpi_lapic_base ? acpi_lapic_base : 0xFEE00000u;
    if (base >= 0x100000000ULL) panic("LAPIC base %p is above the identity map", (void *)base);
    lapic_mmio = (volatile uint32_t *)base;
}

static void
pic_mask_all(void) {
    /* The kernel uses the local APIC timer and IPIs; legacy PIC interrupts
     * are not used.  Masking both 8259A controllers also prevents a pending
     * PIC interrupt from being delivered as ExtINT to the BSP. */
    outb(PIC1_DATA, 0xFF);
    outb(PIC2_DATA, 0xFF);
}

void
pit_udelay(uint32_t usec) {
    /* Channel 2, mode 0 (interrupt on terminal count), binary, 1.19 MHz. */
    uint8_t old = inb(PIT_PORT_61);
    outb(PIT_PORT_61, (uint8_t)((old & ~0x02) | 0x01)); /* gate on, speaker off */

    while (usec > 0) {
        uint32_t chunk = usec > 50000 ? 50000 : usec;
        uint32_t count = (uint32_t)((uint64_t)PIT_FREQUENCY * chunk / 1000000);
        if (count == 0) count = 1;
        if (count > 0xFFFF) count = 0xFFFF;

        outb(PIT_CMD, 0xB0); /* channel 2, lobyte/hibyte, mode 0 */
        outb(PIT_CH2, (uint8_t)(count & 0xFF));
        outb(PIT_CH2, (uint8_t)(count >> 8));

        /* OUT goes high when the counter reaches zero. */
        while (!(inb(PIT_PORT_61) & 0x20)) pause();
        usec -= chunk;
    }
}

static void
lapic_calibrate_timer(void) {
    lapic_write(LAPIC_TIMER_DCR, LAPIC_DCR_DIV16);
    lapic_write(LAPIC_LVT_TIMER, LAPIC_LVT_MASKED | 0xFF);
    lapic_write(LAPIC_TIMER_INIT, 0xFFFFFFFF);

    uint32_t start = lapic_read(LAPIC_TIMER_CUR);
    pit_udelay(10000);
    uint32_t end = lapic_read(LAPIC_TIMER_CUR);
    lapic_write(LAPIC_TIMER_INIT, 0);
    cprintf("LAPIC: calibration id=%u svr=0x%x cur start=0x%x end=0x%x\n",
            lapic_id(), lapic_read(LAPIC_SVR), start, end);

    uint32_t elapsed = start - end;
    if (elapsed < 1000) {
        lapic_timer_hz = 1000000;
        lapic_timer_period = 10000; /* arbitrary but small */
        cprintf("LAPIC: timer calibration failed (elapsed=%u), using %u counts\n",
                elapsed, lapic_timer_period);
        return;
    }

    lapic_timer_hz = elapsed * 100; /* counts in 10 ms -> counts per second */
    lapic_timer_period = elapsed;   /* counts per 10 ms */
    cprintf("LAPIC: timer %u Hz at divide 16, period %u counts (~10 ms)\n",
            lapic_timer_hz, lapic_timer_period);
}

static void
lapic_common_init(void) {
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_DFR, 0xFFFFFFFF); /* flat delivery */
    lapic_write(LAPIC_LDR, 0x01000000);

    /* Keep every local vector source quiet until it is configured. */
    lapic_write(LAPIC_LVT_LINT0, LAPIC_LVT_MASKED);
    lapic_write(LAPIC_LVT_LINT1, LAPIC_LVT_MASKED);
    lapic_write(LAPIC_LVT_THERMAL, LAPIC_LVT_MASKED);
    lapic_write(LAPIC_LVT_PERF, LAPIC_LVT_MASKED);
    lapic_write(LAPIC_LVT_ERROR, LAPIC_LVT_MASKED);

    lapic_write(LAPIC_SVR, LAPIC_SVR_ENABLE | LAPIC_SPURIOUS_VECTOR);
}

static void
lapic_arm_timer(void) {
    lapic_write(LAPIC_TIMER_DCR, LAPIC_DCR_DIV16);
    lapic_write(LAPIC_LVT_TIMER, LAPIC_LVT_PERIODIC | LAPIC_TIMER_VECTOR);
    lapic_write(LAPIC_TIMER_INIT, lapic_timer_period);
}

void
lapic_init_bsp(void) {
    lapic_map();
    pic_mask_all();
    lapic_common_init();
    lapic_calibrate_timer();
    lapic_arm_timer();
}

void
lapic_init_ap(void) {
    lapic_common_init();
    lapic_arm_timer();
}

void
lapic_eoi(void) {
    lapic_write(LAPIC_EOI, 0);
}

uint32_t
lapic_id(void) {
    return lapic_read(LAPIC_ID) >> 24;
}

static void
lapic_wait_icr_idle(void) {
    while (lapic_read(LAPIC_ICR_LO) & LAPIC_ICR_IDLE) pause();
}

void
lapic_send_ipi(uint32_t apic_id, uint8_t vector) {
    lapic_wait_icr_idle();
    lapic_write(LAPIC_ICR_HI, apic_id << 24);
    lapic_write(LAPIC_ICR_LO, vector);
}

void
lapic_send_ipi_all_but_self(uint8_t vector) {
    lapic_wait_icr_idle();
    lapic_write(LAPIC_ICR_LO, LAPIC_ICR_ALL_BUT_SELF | vector);
}

void
lapic_send_init(uint32_t apic_id) {
    lapic_wait_icr_idle();
    lapic_write(LAPIC_ICR_HI, apic_id << 24);
    lapic_write(LAPIC_ICR_LO, LAPIC_ICR_INIT);
}

void
lapic_send_sipi(uint32_t apic_id, uint8_t vector) {
    lapic_wait_icr_idle();
    lapic_write(LAPIC_ICR_HI, apic_id << 24);
    lapic_write(LAPIC_ICR_LO, LAPIC_ICR_STARTUP | vector);
}
