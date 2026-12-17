#include <inc/types.h>
#include <inc/assert.h>
#include <inc/string.h>
#include <inc/memlayout.h>
#include <inc/stdio.h>
#include <inc/x86.h>
#include <inc/uefi.h>
#include <kern/timer.h>
#include <kern/kclock.h>
#include <kern/picirq.h>
#include <kern/trap.h>

#define kilo      (1000ULL)
#define Mega      (kilo * kilo)
#define Giga      (kilo * Mega)
#define Tera      (kilo * Giga)
#define Peta      (kilo * Tera)
#define ULONG_MAX ~0UL

#if LAB <= 6
/* Early variant of memory mapping that does 1:1 aligned area mapping
 * in 2MB pages. You will need to reimplement this code with proper
 * virtual memory mapping in the future. */
void *
mmio_map_region(physaddr_t pa, size_t size) {
    void map_addr_early_boot(uintptr_t addr, uintptr_t addr_phys, size_t sz);
    const physaddr_t base_2mb = 0x200000;
    uintptr_t org = pa;
    size += pa & (base_2mb - 1);
    size += (base_2mb - 1);
    pa &= ~(base_2mb - 1);
    size &= ~(base_2mb - 1);
    map_addr_early_boot(pa, pa, size);
    return (void *)org;
}
void *
mmio_remap_last_region(physaddr_t pa, void *addr, size_t oldsz, size_t newsz) {
    return mmio_map_region(pa, newsz);
}
#endif

struct Timer timertab[MAX_TIMERS];
struct Timer *timer_for_schedule;

struct Timer timer_hpet0 = {
        .timer_name = "hpet0",
        .timer_init = hpet_init,
        .get_cpu_freq = hpet_cpu_frequency,
        .enable_interrupts = hpet_enable_interrupts_tim0,
        .handle_interrupts = hpet_handle_interrupts_tim0,
};

struct Timer timer_hpet1 = {
        .timer_name = "hpet1",
        .timer_init = hpet_init,
        .get_cpu_freq = hpet_cpu_frequency,
        .enable_interrupts = hpet_enable_interrupts_tim1,
        .handle_interrupts = hpet_handle_interrupts_tim1,
};

struct Timer timer_acpipm = {
        .timer_name = "pm",
        .timer_init = acpi_enable,
        .get_cpu_freq = pmtimer_cpu_frequency,
};

void
acpi_enable(void) {
    FADT *fadt = get_fadt();
    if (!fadt) panic("ACPI FADT is unavailable");

    outb(fadt->SMI_CommandPort, fadt->AcpiEnable);
    while ((inw(fadt->PM1aControlBlock) & 1) == 0) /* nothing */
        ;
}

RSDP *
get_rsdp(void) {
    physaddr_t pa = uefi_lp->ACPIRoot;
    if (!pa) return NULL;

    return mmio_map_region(pa, sizeof(RSDP));
}

static bool
acpi_checksum_valid(const void *table, size_t length) {
    const uint8_t *bytes = table;
    uint8_t sum = 0;
    for (size_t i = 0; i < length; ++i)
        sum += bytes[i];
    return sum == 0;
}

static ACPISDTHeader *
acpi_map_table(physaddr_t pa, const char *sign) {
    if (!pa) return NULL;

    ACPISDTHeader *header = mmio_map_region(pa, sizeof(*header));
    if (memcmp(header->Signature, sign, sizeof(header->Signature)) != 0)
        return NULL;

    size_t length = header->Length;
    if (length < sizeof(*header)) return NULL;

    header = mmio_remap_last_region(pa, header, sizeof(*header), length);
    return acpi_checksum_valid(header, length) ? header : NULL;
}

static void *
acpi_find_table(const char *sign) {
    const RSDP *rsdp = get_rsdp();
    if (!rsdp || memcmp(rsdp->Signature, "RSD PTR ", sizeof(rsdp->Signature)) != 0 ||
        !acpi_checksum_valid(rsdp, offsetof(RSDP, Length)))
        return NULL;

    bool use_xsdt = rsdp->Revision >= 2 && rsdp->Length >= sizeof(*rsdp) && rsdp->XsdtAddress;
    physaddr_t root_pa = use_xsdt ? rsdp->XsdtAddress : rsdp->RsdtAddress;
    size_t entry_size = use_xsdt ? sizeof(uint64_t) : sizeof(uint32_t);
    ACPISDTHeader *root = acpi_map_table(root_pa, use_xsdt ? "XSDT" : "RSDT");
    if (!root) return NULL;

    size_t entries_length = root->Length - sizeof(*root);
    if (entries_length % entry_size != 0) return NULL;

    const uint8_t *entries = (const uint8_t *)(root + 1);
    for (size_t offset = 0; offset < entries_length; offset += entry_size) {
        uint64_t table_pa = 0;
        memcpy(&table_pa, entries + offset, entry_size);
        ACPISDTHeader *table = acpi_map_table(table_pa, sign);
        if (table) return table;
    }

    return NULL;
}

/* Obtain and map FADT ACPI table address. */
FADT *
get_fadt(void) {
    FADT *fadt = acpi_find_table("FACP");
    size_t legacy_length = offsetof(FADT, ResetReg);
    if (!fadt || fadt->h.Length < legacy_length) return NULL;

    return fadt;
}

HPET *
get_hpet(void) {
    HPET *hpet = acpi_find_table("HPET");
    if (!hpet || hpet->h.Length < sizeof(*hpet)) return NULL;

    return hpet;
}

/* Getting physical HPET timer address from its table. */
HPETRegister *
hpet_register(void) {
    HPET *hpet_timer = get_hpet();
    if (!hpet_timer || !hpet_timer->address.address) panic("hpet is unavailable\n");
    if (hpet_timer->address.address_space_id != 0)
        panic("HPET registers are not in system memory\n");

    uintptr_t paddr = hpet_timer->address.address;
    return mmio_map_region(paddr, sizeof(HPETRegister));
}

/* Debug HPET timer state. */
void
hpet_print_struct(void) {
    HPET *hpet = get_hpet();
    assert(hpet != NULL);
    cprintf("signature = %s\n", (hpet->h).Signature);
    cprintf("length = %08x\n", (hpet->h).Length);
    cprintf("revision = %08x\n", (hpet->h).Revision);
    cprintf("checksum = %08x\n", (hpet->h).Checksum);

    cprintf("oem_revision = %08x\n", (hpet->h).OEMRevision);
    cprintf("creator_id = %08x\n", (hpet->h).CreatorID);
    cprintf("creator_revision = %08x\n", (hpet->h).CreatorRevision);

    cprintf("hardware_rev_id = %08x\n", hpet->hardware_rev_id);
    cprintf("comparator_count = %08x\n", hpet->comparator_count);
    cprintf("counter_size = %08x\n", hpet->counter_size);
    cprintf("reserved = %08x\n", hpet->reserved);
    cprintf("legacy_replacement = %08x\n", hpet->legacy_replacement);
    cprintf("pci_vendor_id = %08x\n", hpet->pci_vendor_id);
    cprintf("hpet_number = %08x\n", hpet->hpet_number);
    cprintf("minimum_tick = %08x\n", hpet->minimum_tick);

    cprintf("address_structure:\n");
    cprintf("address_space_id = %08x\n", (hpet->address).address_space_id);
    cprintf("register_bit_width = %08x\n", (hpet->address).register_bit_width);
    cprintf("register_bit_offset = %08x\n", (hpet->address).register_bit_offset);
    cprintf("address = %08lx\n", (unsigned long)(hpet->address).address);
}

static volatile HPETRegister *hpetReg;
/* HPET timer period (in femtoseconds) */
static uint64_t hpetFemto = 0;
/* HPET timer frequency */
static uint64_t hpetFreq = 0;

/* HPET timer initialisation */
void
hpet_init() {
    if (hpetReg == NULL) {
        nmi_disable();
        hpetReg = hpet_register();
        uint64_t cap = hpetReg->GCAP_ID;
        hpetFemto = (uintptr_t)(cap >> 32);
        if (!(cap & HPET_LEG_RT_CAP)) panic("HPET has no LegacyReplacement mode");

        // cprintf("hpetFemto = %llu\n", hpetFemto);
        hpetFreq = (1 * Peta) / hpetFemto;
        // cprintf("HPET: Frequency = %d.%03dMHz\n", (uintptr_t)(hpetFreq / Mega), (uintptr_t)(hpetFreq % Mega));
        /* Enable ENABLE_CNF bit to enable timer */
        hpetReg->GEN_CONF |= HPET_ENABLE_CNF;
        nmi_enable();
    }
}

/* HPET register contents debugging. */
void
hpet_print_reg(void) {
    cprintf("GCAP_ID = %016lx\n", (unsigned long)hpetReg->GCAP_ID);
    cprintf("GEN_CONF = %016lx\n", (unsigned long)hpetReg->GEN_CONF);
    cprintf("GINTR_STA = %016lx\n", (unsigned long)hpetReg->GINTR_STA);
    cprintf("MAIN_CNT = %016lx\n", (unsigned long)hpetReg->MAIN_CNT);
    cprintf("TIM0_CONF = %016lx\n", (unsigned long)hpetReg->TIM0_CONF);
    cprintf("TIM0_COMP = %016lx\n", (unsigned long)hpetReg->TIM0_COMP);
    cprintf("TIM0_FSB = %016lx\n", (unsigned long)hpetReg->TIM0_FSB);
    cprintf("TIM1_CONF = %016lx\n", (unsigned long)hpetReg->TIM1_CONF);
    cprintf("TIM1_COMP = %016lx\n", (unsigned long)hpetReg->TIM1_COMP);
    cprintf("TIM1_FSB = %016lx\n", (unsigned long)hpetReg->TIM1_FSB);
    cprintf("TIM2_CONF = %016lx\n", (unsigned long)hpetReg->TIM2_CONF);
    cprintf("TIM2_COMP = %016lx\n", (unsigned long)hpetReg->TIM2_COMP);
    cprintf("TIM2_FSB = %016lx\n", (unsigned long)hpetReg->TIM2_FSB);
}

/* HPET main timer counter value. */
uint64_t
hpet_get_main_cnt(void) {
    return hpetReg->MAIN_CNT;
}

static void
hpet_enable_periodic(unsigned timer, uint64_t period_fs, uint8_t irq) {
    if (timer > ((hpetReg->GCAP_ID >> 8) & 0x1f))
        panic("HPET comparator %u is unavailable", timer);

    volatile uint8_t *regs = (volatile uint8_t *)hpetReg + offsetof(HPETRegister, TIM0_CONF) +
                             timer * HPET_TN_STRIDE;
    volatile uint64_t *config = (volatile uint64_t *)(regs + HPET_TN_TIM_CONF_OFFSET);
    volatile uint64_t *comparator = (volatile uint64_t *)(regs + HPET_TN_TIM_COMP_OFFSET);
    uint64_t timer_config = *config;
    if (!(timer_config & HPET_TN_PER_INT_CAP))
        panic("HPET comparator %u does not support periodic interrupts", timer);

    uint64_t ticks = CEILDIV(period_fs, hpetFemto);
    if (!(timer_config & HPET_TN_SIZE_CAP) && ticks > UINT32_MAX)
        panic("HPET period exceeds the range of comparator %u", timer);

    uint64_t global_config = hpetReg->GEN_CONF | HPET_LEG_RT_CNF;
    hpetReg->GEN_CONF = global_config & ~HPET_ENABLE_CNF;

    timer_config &= ~(HPET_TN_INT_TYPE_CNF | HPET_TN_FSB_EN_CNF | HPET_TN_32MODE_CNF);
    *config = timer_config | HPET_TN_TYPE_CNF | HPET_TN_INT_ENB_CNF | HPET_TN_VAL_SET_CNF;

    *comparator = hpetReg->MAIN_CNT + ticks;
    *comparator = ticks;

    pic_irq_unmask(irq);
    hpetReg->GEN_CONF = global_config | HPET_ENABLE_CNF;
}

void
hpet_enable_interrupts_tim0(void) {
    hpet_enable_periodic(0, Peta / 2, IRQ_TIMER);
}

void
hpet_enable_interrupts_tim1(void) {
    hpet_enable_periodic(1, 3 * Peta / 2, IRQ_CLOCK);
}

void
hpet_handle_interrupts_tim0(void) {
    pic_send_eoi(IRQ_TIMER);
}

void
hpet_handle_interrupts_tim1(void) {
    pic_send_eoi(IRQ_CLOCK);
}

/* Calculate CPU frequency in Hz with the help with HPET timer.
 * HINT Use hpet_get_main_cnt function and do not forget about
 * about pause instruction. */
uint64_t
hpet_cpu_frequency(void) {
    static uint64_t cpu_freq;

    // LAB 5: Your code here

    return cpu_freq;
}

uint32_t
pmtimer_get_timeval(void) {
    FADT *fadt = get_fadt();
    if (!fadt || !fadt->PMTimerBlock) panic("ACPI PM timer is unavailable");

    return inl(fadt->PMTimerBlock);
}

/* Calculate CPU frequency in Hz with the help with ACPI PowerManagement timer.
 * HINT Use pmtimer_get_timeval function and do not forget that ACPI PM timer
 *      can be 24-bit or 32-bit. */
uint64_t
pmtimer_cpu_frequency(void) {
    static uint64_t cpu_freq;

    // LAB 5: Your code here

    return cpu_freq;
}
