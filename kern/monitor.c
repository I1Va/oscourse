/* Simple command-line kernel monitor useful for
 * controlling the kernel and exploring the system interactively. */

#include <inc/stdio.h>
#include <inc/string.h>
#include <inc/memlayout.h>
#include <inc/assert.h>
#include <inc/env.h>
#include <inc/x86.h>

#include <kern/console.h>
#include <kern/monitor.h>
#include <kern/kdebug.h>
#include <inc/uefi.h>
#include <inc/elf.h>

#define WHITESPACE "\t\r\n "
#define MAXARGS    16

/* Functions implementing monitor commands */
int mon_help(int argc, char **argv, struct Trapframe *tf);
int mon_kerninfo(int argc, char **argv, struct Trapframe *tf);
int mon_backtrace(int argc, char **argv, struct Trapframe *tf);
int heuristic_mon_backtrace(int argc, char **argv, struct Trapframe *tf);
int mon_chatgpt(int argc, char **argv, struct Trapframe *tf);

struct Command {
    const char *name;
    const char *desc;
    /* return -1 to force monitor to exit */
    int (*func)(int argc, char **argv, struct Trapframe *tf);
};

static struct Command commands[] = {
        {"help", "Display this list of commands", mon_help},
        {"kerninfo", "Display information about the kernel", mon_kerninfo},
        {"backtrace", "Print stack backtrace", mon_backtrace},
        {"heuristic_backtrace", "Print stack backtrace without frame pointers or DWARF", heuristic_mon_backtrace},
        {"chatgpt", "Launch chatgpt AI assistant", mon_chatgpt},
};
#define NCOMMANDS (sizeof(commands) / sizeof(commands[0]))

/* Implementations of basic kernel monitor commands */

int
mon_help(int argc, char **argv, struct Trapframe *tf) {
    for (size_t i = 0; i < NCOMMANDS; i++)
        cprintf("%s - %s\n", commands[i].name, commands[i].desc);
    return 0;
}

int
mon_kerninfo(int argc, char **argv, struct Trapframe *tf) {
    extern char _head64[], entry[], etext[], edata[], end[];

    cprintf("Special kernel symbols:\n");
    cprintf("  _head64 %16lx (virt)  %16lx (phys)\n", (unsigned long)_head64, (unsigned long)_head64);
    cprintf("  entry   %16lx (virt)  %16lx (phys)\n", (unsigned long)entry, (unsigned long)entry - KERN_BASE_ADDR);
    cprintf("  etext   %16lx (virt)  %16lx (phys)\n", (unsigned long)etext, (unsigned long)etext - KERN_BASE_ADDR);
    cprintf("  edata   %16lx (virt)  %16lx (phys)\n", (unsigned long)edata, (unsigned long)edata - KERN_BASE_ADDR);
    cprintf("  end     %16lx (virt)  %16lx (phys)\n", (unsigned long)end, (unsigned long)end - KERN_BASE_ADDR);
    cprintf("Kernel executable memory footprint: %luKB\n", (unsigned long)ROUNDUP(end - entry, 1024) / 1024);
    return 0;
}


#define HEUR_SYMBOL_NAME_MAX 64

bool
is_call_instr(uint64_t ret_addr, uint64_t *abs_target_vaddr) {
    uint8_t *p = (uint8_t *)ret_addr;

    /* call rel32 : E8 id                      (5 bytes) */
    if (p[-5] == 0xE8) {
        int32_t disp = *(int32_t *)(p - 4);
        *abs_target_vaddr = ret_addr + disp;
        return true;
    }
    /* call [rip+disp32] : FF 15 id             (6 bytes) -- GOT/PLT calls */
    if (p[-6] == 0xFF && p[-5] == 0x15) {
        int32_t disp = *(int32_t *)(p - 4);
        *abs_target_vaddr = ret_addr + disp;
        return true;
    }
    /* call [base+index*scale+disp32] : (REX) FF ModRM SIB disp32 (7-8 bytes) */
    if (p[-7] == 0xFF && (p[-6] & 0xC0) == 0x80 && (p[-6] & 0x07) == 0x04) {
        *abs_target_vaddr = 0;
        return true;
    }
    if (p[-8] >= 0x40 && p[-8] <= 0x4F && p[-7] == 0xFF &&
        (p[-6] & 0xC0) == 0x80 && (p[-6] & 0x07) == 0x04) {
        *abs_target_vaddr = 0;
        return true;
    }
    /* call reg : FF D0-D7, optionally REX-prefixed (2-3 bytes) */
    if (p[-2] == 0xFF && (p[-1] & 0xF8) == 0xD0) {
        *abs_target_vaddr = 0;
        return true;
    }
    if (p[-3] >= 0x40 && p[-3] <= 0x4F &&
        p[-2] == 0xFF && (p[-1] & 0xF8) == 0xD0) {
        *abs_target_vaddr = 0;
        return true;
    }
    return false;
}

bool
get_symbol_name_by_ptr(uint64_t ptr, uint64_t symtab_start_vaddr, uint64_t symtab_end_vaddr,
                        char *symbol_name, size_t name_bufsiz, uint64_t *sym_value) {
    struct Elf64_Sym *symtab = (struct Elf64_Sym *)symtab_start_vaddr;
    struct Elf64_Sym *symtab_end = (struct Elf64_Sym *)symtab_end_vaddr;
    const char *strtab = (const char *)uefi_lp->StringTableStart;

    for (struct Elf64_Sym *sym = symtab; sym < symtab_end; sym++) {
        if (ELF64_ST_TYPE(sym->st_info) != STT_FUNC) continue;
        if (ptr >= sym->st_value && ptr < sym->st_value + sym->st_size) {
            strncpy(symbol_name, strtab + sym->st_name, name_bufsiz - 1);
            symbol_name[name_bufsiz - 1] = '\0';
            *sym_value = sym->st_value;
            return true;
        }
    }
    return false;
}

int
heuristic_mon_backtrace(int argc, char **argv, struct Trapframe *tf) {
    cprintf("Stack backtrace (heuristic, no frame pointers):\n");

    extern char entry[], etext[];
    extern char bootstacktop[];

    uint64_t stack_top = (uint64_t) bootstacktop;
    cprintf("rsp: %ld\n", read_rsp());
    for (uint64_t rsp = read_rsp(); rsp < stack_top; rsp += 8) {
        uint64_t ret_addr_candidate = *(uint64_t *)rsp;

        if (!((uint64_t)entry <= ret_addr_candidate && ret_addr_candidate < (uint64_t)etext))
            continue;

        uint64_t call_target;
        if (!is_call_instr(ret_addr_candidate, &call_target)) continue;

        char callee_name[HEUR_SYMBOL_NAME_MAX];
        uint64_t callee_addr;
        if (call_target) {
            if (!get_symbol_name_by_ptr(call_target, uefi_lp->SymbolTableStart,
                                         uefi_lp->SymbolTableEnd, callee_name,
                                         sizeof(callee_name), &callee_addr) ||
                callee_addr != call_target)
                continue;
        }

        char caller_name[HEUR_SYMBOL_NAME_MAX];
        uint64_t caller_addr;
        bool caller_known;
        const char *caller_src;
        struct Ripdebuginfo info;
        if (debuginfo_rip(ret_addr_candidate, &info) == 0) {
            strncpy(caller_name, info.rip_fn_name, sizeof(caller_name) - 1);
            caller_name[sizeof(caller_name) - 1] = '\0';
            caller_addr = info.rip_fn_addr;
            caller_known = true;
            caller_src = "dwarf";
        } else {
            caller_known = get_symbol_name_by_ptr(
                    ret_addr_candidate - 1, uefi_lp->SymbolTableStart,
                    uefi_lp->SymbolTableEnd, caller_name, sizeof(caller_name), &caller_addr);
            caller_src = "symtab";
        }

        cprintf("  ret=%016lx  caller=%s+%ld [%s]  callee=%s\n",
                ret_addr_candidate,
                caller_known ? caller_name : "<unknown>",
                caller_known ? (long)(ret_addr_candidate - caller_addr) : 0L,
                caller_known ? caller_src : "none",
                call_target ? callee_name : "<unknown, indirect call>");
    }

    return 0;
}


#ifdef KERN_FRAME_POINTER

int
mon_backtrace(int argc, char **argv, struct Trapframe *tf) {
    cprintf("Stack backtrace:\n");

    uint64_t current_rbp = read_rbp();
    while (current_rbp != 0) {
        uint64_t current_rip = *((uint64_t *) (current_rbp + 8));
        cprintf("rbp %016lx  rip %016lx\n", current_rbp, current_rip);
        struct Ripdebuginfo info;
        if (debuginfo_rip(current_rip, &info) == 0) {
            cprintf("         %s:%d: %.*s+%ld\n",
                    info.rip_file, info.rip_line,
                    info.rip_fn_namelen, info.rip_fn_name,
                    (long)(current_rip - info.rip_fn_addr));
        }

        current_rbp = *((uint64_t *) (current_rbp));
    }

    return 0;
}

#else

int
mon_backtrace(int argc, char **argv, struct Trapframe *tf) {
    return heuristic_mon_backtrace(argc, argv, tf);
}

#endif

int mon_chatgpt(int argc, char **argv, struct Trapframe *tf) {
    cprintf("What is on your mind today?\n");
    return 0;
}


/* Kernel monitor command interpreter */

static int
runcmd(char *buf, struct Trapframe *tf) {
    int argc = 0;
    char *argv[MAXARGS];

    argv[0] = NULL;

    /* Parse the command buffer into whitespace-separated arguments */
    for (;;) {
        /* gobble whitespace */
        while (*buf && strchr(WHITESPACE, *buf)) *buf++ = 0;
        if (!*buf) break;

        /* save and scan past next arg */
        if (argc == MAXARGS - 1) {
            cprintf("Too many arguments (max %d)\n", MAXARGS);
            return 0;
        }
        argv[argc++] = buf;
        while (*buf && !strchr(WHITESPACE, *buf)) buf++;
    }
    argv[argc] = NULL;

    /* Lookup and invoke the command */
    if (!argc) return 0;
    for (size_t i = 0; i < NCOMMANDS; i++) {
        if (strcmp(argv[0], commands[i].name) == 0)
            return commands[i].func(argc, argv, tf);
    }

    cprintf("Unknown command '%s'\n", argv[0]);
    return 0;
}

void
monitor(struct Trapframe *tf) {

    cprintf("Welcome to the JOS kernel monitor!\n");
    cprintf("Type 'help' for a list of commands.\n");

    char *buf;
    do buf = readline("K> ");
    while (!buf || runcmd(buf, tf) >= 0);
}
