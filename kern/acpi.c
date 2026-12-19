#include <inc/assert.h>
#include <inc/memlayout.h>
#include <inc/stdio.h>
#include <inc/string.h>
#include <inc/x86.h>
#include <inc/uefi.h>

#include <kern/acpi.h>
#include <kern/cpu.h>

#define ACPI_RSDP_SIGNATURE "RSD PTR "
#define ACPI_MADT_SIGNATURE "APIC"

#define ACPI_LAPIC_DEFAULT 0xFEE00000u

uint32_t acpi_lapic_ids[NCPU];
uint32_t acpi_ncpu;
uint32_t acpi_lapic_base = ACPI_LAPIC_DEFAULT;

struct acpi_rsdp {
    char signature[8];
    uint8_t checksum;
    char oem_id[6];
    uint8_t revision;
    uint32_t rsdt_address;
    uint32_t length;
    uint64_t xsdt_address;
} __attribute__((packed));

struct acpi_sdt_header {
    char signature[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    char oem_id[6];
    char oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed));

struct acpi_madt {
    struct acpi_sdt_header header;
    uint32_t local_apic_address;
    uint32_t flags;
} __attribute__((packed));

struct acpi_madt_entry {
    uint8_t type;
    uint8_t length;
} __attribute__((packed));

#define ACPI_MADT_TYPE_LAPIC  0
#define ACPI_MADT_TYPE_X2APIC 9

uint32_t
acpi_cpuid_apic_id(void) {
    uint32_t ebx;
    cpuid(1, NULL, &ebx, NULL, NULL);
    return ebx >> 24;
}

static bool
acpi_checksum_ok(const void *base, size_t len) {
    const uint8_t *p = base;
    uint8_t sum = 0;
    for (size_t i = 0; i < len; i++) sum = (uint8_t)(sum + p[i]);
    return sum == 0;
}

/* ACPI tables are only guaranteed to be byte-addressable; QEMU in particular
 * may place the RSDT/XSDT at addresses that are not 4- or 8-byte aligned.
 * memcpy keeps the compiler from emitting (and UBSAN from reporting) an
 * unaligned typed load. */
static uint32_t
acpi_read_u32(const void *p) {
    uint32_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static uint64_t
acpi_read_u64(const void *p) {
    uint64_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static const struct acpi_rsdp *
acpi_find_rsdp(void) {
    if (!uefi_lp || !uefi_lp->ACPIRoot) return NULL;

    const struct acpi_rsdp *rsdp = (const struct acpi_rsdp *)(uintptr_t)uefi_lp->ACPIRoot;
    if (memcmp(rsdp->signature, ACPI_RSDP_SIGNATURE, 8) == 0 &&
        acpi_checksum_ok(rsdp, 20))
        return rsdp;

    cprintf("ACPI: loader RSDP at %p is invalid\n", (const void *)rsdp);
    return NULL;
}

static const struct acpi_sdt_header *
acpi_find_table(const struct acpi_rsdp *rsdp, const char *signature) {
    const struct acpi_sdt_header *sdt;
    size_t entries;
    size_t entry_size;
    const uint8_t *rsdp_bytes = (const uint8_t *)rsdp;
    uint32_t rsdt_address = acpi_read_u32(rsdp_bytes + 16);
    uint64_t xsdt_address = acpi_read_u64(rsdp_bytes + 24);
    uint8_t revision = rsdp_bytes[15];

    if (revision >= 2 && xsdt_address) {
        sdt = (const struct acpi_sdt_header *)(uintptr_t)xsdt_address;
        entry_size = sizeof(uint64_t);
    } else {
        sdt = (const struct acpi_sdt_header *)(uintptr_t)rsdt_address;
        entry_size = sizeof(uint32_t);
    }

    if (sdt == NULL) return NULL;
    uint32_t length = acpi_read_u32((const uint8_t *)sdt + 4);
    if (length < sizeof(*sdt)) return NULL;
    if (!acpi_checksum_ok(sdt, length)) {
        cprintf("ACPI: bad checksum in table %.4s\n", sdt->signature);
        return NULL;
    }
    entries = (length - sizeof(*sdt)) / entry_size;
    const uint8_t *entry_base = (const uint8_t *)(sdt + 1);
    for (size_t i = 0; i < entries; i++) {
        uint64_t phys;
        if (entry_size == sizeof(uint64_t))
            phys = acpi_read_u64(entry_base + i * entry_size);
        else
            phys = acpi_read_u32(entry_base + i * entry_size);
        if (phys == 0 || phys >= 0x100000000ULL) continue;

        const struct acpi_sdt_header *table = (const struct acpi_sdt_header *)(uintptr_t)phys;
        if (memcmp(table->signature, signature, 4) == 0) return table;
    }
    return NULL;
}

static void
acpi_add_cpu(uint32_t apic_id) {
    for (uint32_t i = 0; i < acpi_ncpu; i++)
        if (acpi_lapic_ids[i] == apic_id) return;
    if (acpi_ncpu >= NCPU) {
        cprintf("ACPI: ignoring APIC ID %u, NCPU limit is %d\n", apic_id, NCPU);
        return;
    }
    acpi_lapic_ids[acpi_ncpu++] = apic_id;
}

static void
acpi_sort_aps(uint32_t bsp_index) {
    /* Keep the BSP at index 0 and order the remaining APIC IDs ascending.
     * A stable order makes boot logs and test output deterministic. */
    uint32_t bsp = acpi_lapic_ids[bsp_index];
    acpi_lapic_ids[bsp_index] = acpi_lapic_ids[0];
    acpi_lapic_ids[0] = bsp;

    for (uint32_t i = 1; i < acpi_ncpu; i++) {
        uint32_t value = acpi_lapic_ids[i];
        uint32_t j = i;
        while (j > 1 && acpi_lapic_ids[j - 1] > value) {
            acpi_lapic_ids[j] = acpi_lapic_ids[j - 1];
            j--;
        }
        acpi_lapic_ids[j] = value;
    }
}

static void
acpi_parse_madt(const struct acpi_madt *madt) {
    uint32_t bsp_id = acpi_cpuid_apic_id();
    uint32_t bsp_index = UINT32_MAX;
    const uint8_t *base = (const uint8_t *)madt;
    uint32_t madt_length = acpi_read_u32(base + 4);
    const uint8_t *p = base + sizeof(*madt);
    const uint8_t *end = base + madt_length;

    acpi_ncpu = 0;
    uint32_t lapic_address = acpi_read_u32(base + 36);
    acpi_lapic_base = lapic_address ? lapic_address : ACPI_LAPIC_DEFAULT;

    while (p + sizeof(struct acpi_madt_entry) <= end) {
        const struct acpi_madt_entry *entry = (const struct acpi_madt_entry *)p;
        if (entry->length < sizeof(*entry) || p + entry->length > end) break;

        if (entry->type == ACPI_MADT_TYPE_LAPIC && entry->length >= 8) {
            uint32_t apic_id = p[3];
            uint32_t flags = acpi_read_u32(p + 4);
            if (!(flags & 1)) {
                cprintf("ACPI: CPU APIC ID %u is disabled\n", apic_id);
            } else {
                if (apic_id == bsp_id) bsp_index = acpi_ncpu;
                acpi_add_cpu(apic_id);
            }
        } else if (entry->type == ACPI_MADT_TYPE_X2APIC && entry->length >= 12) {
            uint32_t apic_id = acpi_read_u32(p + 4);
            cprintf("ACPI: x2APIC ID %u ignored (xAPIC MMIO only)\n", apic_id);
        }
        p += entry->length;
    }

    if (acpi_ncpu == 0) {
        acpi_add_cpu(bsp_id);
        bsp_index = 0;
    } else if (bsp_index == UINT32_MAX) {
        /* Firmware sometimes omits the BSP.  Put it in front. */
        cprintf("ACPI: BSP APIC ID %u is missing from MADT, adding it\n", bsp_id);
        if (acpi_ncpu >= NCPU) acpi_ncpu = NCPU - 1;
        for (uint32_t i = acpi_ncpu; i > 0; i--) acpi_lapic_ids[i] = acpi_lapic_ids[i - 1];
        acpi_lapic_ids[0] = bsp_id;
        acpi_ncpu++;
        bsp_index = 0;
    }
    acpi_sort_aps(bsp_index);
}

int
acpi_init(void) {
    const struct acpi_rsdp *rsdp;
    const struct acpi_madt *madt;

    acpi_ncpu = 0;
    acpi_lapic_base = ACPI_LAPIC_DEFAULT;

    rsdp = acpi_find_rsdp();
    if (rsdp == NULL) {
        cprintf("ACPI: RSDP not found, SMP disabled\n");
        acpi_lapic_ids[0] = acpi_cpuid_apic_id();
        acpi_ncpu = 1;
        ncpu = 1;
        return -1;
    }

    madt = (const struct acpi_madt *)acpi_find_table(rsdp, ACPI_MADT_SIGNATURE);
    if (madt == NULL) {
        cprintf("ACPI: MADT not found, SMP disabled\n");
        acpi_lapic_ids[0] = acpi_cpuid_apic_id();
        acpi_ncpu = 1;
        ncpu = 1;
        return -1;
    }

    acpi_parse_madt(madt);
    if (acpi_ncpu == 0) {
        acpi_lapic_ids[0] = acpi_cpuid_apic_id();
        acpi_ncpu = 1;
        ncpu = 1;
        return -1;
    }

    cprintf("ACPI: %u CPU(s), LAPIC at %p:", acpi_ncpu, (void *)(uintptr_t)acpi_lapic_base);
    for (uint32_t i = 0; i < acpi_ncpu; i++) cprintf(" %u", acpi_lapic_ids[i]);
    cprintf("\n");
    ncpu = acpi_ncpu;
    return 0;
}
