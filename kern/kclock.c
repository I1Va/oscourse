/* See COPYRIGHT for copyright information. */

#include <inc/x86.h>
#include <kern/kclock.h>
#include <kern/timer.h>
#include <kern/trap.h>
#include <kern/picirq.h>

static uint64_t
cmos_select(uint8_t reg) {
    uint64_t flags = read_rflags();
    asm volatile("cli" ::: "memory");
    outb(CMOS_CMD, reg | CMOS_NMI_LOCK);
    return flags;
}

uint8_t
cmos_read8(uint8_t reg) {
    uint64_t flags = cmos_select(reg);
    uint8_t res = inb(CMOS_DATA);
    nmi_enable();
    write_rflags(flags);
    return res;
}

void
cmos_write8(uint8_t reg, uint8_t value) {
    uint64_t flags = cmos_select(reg);
    outb(CMOS_DATA, value);
    nmi_enable();
    write_rflags(flags);
}

uint16_t
cmos_read16(uint8_t reg) {
    return cmos_read8(reg) | (cmos_read8(reg + 1) << 8);
}

static void
rtc_timer_pic_interrupt(void) {
    // LAB 4: Your code here
    // Enable PIC interrupts.
    pic_irq_unmask(IRQ_CLOCK);
}

static void
rtc_timer_pic_handle(void) {
    rtc_check_status();
    pic_send_eoi(IRQ_CLOCK);
}

struct Timer timer_rtc = {
        .timer_name = "rtc",
        .timer_init = rtc_timer_init,
        .enable_interrupts = rtc_timer_pic_interrupt,
        .handle_interrupts = rtc_timer_pic_handle,
};

void
rtc_timer_init(void) {    
    uint8_t reg_a = cmos_read8(RTC_AREG);
    cmos_write8(RTC_AREG, (reg_a & 0xF0) | 0x0F);   // RS = 15 -> 2 Hz

    uint8_t reg_b = cmos_read8(RTC_BREG);
    cmos_write8(RTC_BREG, reg_b | RTC_PIE);
}

uint8_t
rtc_check_status(void) {
    // LAB 4: Your code here
    return cmos_read8(RTC_CREG);
}
