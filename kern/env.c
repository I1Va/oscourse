/* See COPYRIGHT for copyright information. */

#include <inc/x86.h>
#include <inc/mmu.h>
#include <inc/error.h>
#include <inc/string.h>
#include <inc/assert.h>
#include <inc/elf.h>

#include <kern/env.h>
#include <kern/monitor.h>
#include <kern/sched.h>
#include <kern/kdebug.h>
#include <kern/macro.h>
#include <kern/traceopt.h>

#ifdef CONFIG_KSPACE
/* All environments */
struct Env env_array[NENV];
_Alignas(PAGE_SIZE) uint8_t kernel_thread_stacks[NENV][PROG_STACK_SIZE];
struct Env *envs = env_array;
#else
/* All environments */
struct Env *envs = NULL;
#endif

/* Free environment list (linked by Env->env_link) */
static struct Env *env_free_list;

/* NOTE: Should be at least LOGNENV */
#define ENVGENSHIFT 12

_Static_assert(sizeof(struct PushRegs) == 120, "Trapframe register block");
_Static_assert(sizeof(struct Trapframe) == 192, "Trapframe must not overlap Env fields");

/* Debug invariant: the free list must be acyclic and contain exactly the Env
 * slots whose status is ENV_FREE.  A violation points at a double free, a
 * stale link or memory corruption of the envs[] array. */
static void
env_validate_free_list(void) {
    uint32_t listed = 0;
    struct Env *env = env_free_list;
    while (env) {
        if (++listed > NENV) panic("env free list is cyclic");
        env = env->env_link;
    }

    uint32_t free_slots = 0;
    for (uint32_t i = 0; i < NENV; i++)
        if (envs[i].env_status == ENV_FREE) free_slots++;

    if (listed != free_slots)
        panic("env free list has %u entries but %u FREE slots", listed, free_slots);
}

/* Converts an envid to an env pointer.
 *
 * Callers must either hold env_lock or know that the target cannot be freed
 * concurrently (environment creation during boot).  kthread_join() calls it
 * with env_lock held.
 */
int
envid2env(envid_t envid, struct Env **env_store, bool need_check_perm) {
    struct Env *env;

    /* If envid is zero, return the current environment. */
    if (!envid) {
        *env_store = curenv;
        return *env_store ? 0 : -E_BAD_ENV;
    }

    env = &envs[ENVX(envid)];
    if (env->env_status == ENV_FREE || env->env_id != envid) {
        *env_store = NULL;
        return -E_BAD_ENV;
    }

    if (need_check_perm && env != curenv && curenv &&
        env->env_parent_id != curenv->env_id) {
        *env_store = NULL;
        return -E_BAD_ENV;
    }

    *env_store = env;
    return 0;
}

/* Mark all environments as free and build the free list. */
void
env_init(void) {
    if (envs == NULL) panic("envs == NULL");

    spin_initlock(&env_lock);

    for (int64_t i = NENV - 1; i >= 0; i--) {
        envs[i].env_id = 0;
        env_free_list = &envs[i];
        envs[i].env_link = (i != NENV - 1) ? &envs[i + 1] : NULL;
        envs[i].env_status = ENV_FREE;
        envs[i].env_affinity = 0;
        envs[i].env_cpu = -1;
        envs[i].env_join_target = 0;
        envs[i].env_exit_value = NULL;
        envs[i].env_start_fn = NULL;
        envs[i].env_start_arg = NULL;
        envs[i].env_name = NULL;
        envs[i].env_reap_pending = false;
    }
}

/* Allocate a new environment.  The caller holds env_lock. */
int
env_alloc_locked(struct Env **newenv_store, envid_t parent_id, enum EnvType type) {
    struct Env *env;
    if (!(env = env_free_list)) return -E_NO_FREE_ENV;

    if (env->env_status != ENV_FREE)
        panic("env_alloc: free-list slot %ld has status %u", (long)(env - envs),
              env->env_status);

    /* Generate an env_id for this environment */
    int32_t generation = (env->env_id + (1 << ENVGENSHIFT)) & ~(NENV - 1);
    if (generation <= 0) generation = 1 << ENVGENSHIFT;
    env->env_id = generation | (env - envs);

    env->env_parent_id = parent_id;
#ifdef CONFIG_KSPACE
    env->env_type = ENV_TYPE_KERNEL;
#else
    env->env_type = type;
#endif
    env->env_status = ENV_RUNNABLE;
    env->env_runs = 0;

    memset(&env->env_tf, 0, sizeof(env->env_tf));

    env->env_affinity = cpu_present_mask();
    env->env_cpu = -1;
    env->env_join_target = 0;
    env->env_exit_value = NULL;
    env->env_start_fn = NULL;
    env->env_start_arg = NULL;
    env->env_name = NULL;
    env->env_reap_pending = false;

#ifdef CONFIG_KSPACE
    env->env_tf.tf_ds = GD_KD;
    env->env_tf.tf_es = GD_KD;
    env->env_tf.tf_ss = GD_KD;
    env->env_tf.tf_cs = GD_KT;

    /* Each Env slot has a fixed private stack in the kernel image.  The
     * index is stable for the lifetime of the slot, so the address of a
     * saved stack does not change when an env is recycled. */
    env->env_tf.tf_rsp = env_stack_top(env->env_id);
#else
    env->env_tf.tf_ds = GD_UD | 3;
    env->env_tf.tf_es = GD_UD | 3;
    env->env_tf.tf_ss = GD_UD | 3;
    env->env_tf.tf_cs = GD_UT | 3;
    env->env_tf.tf_rsp = USER_STACK_TOP;
#endif
    env->env_tf.tf_rflags = FL_IF;

    env_free_list = env->env_link;
    env->env_link = NULL;
    *newenv_store = env;

    env_validate_free_list();

    if (trace_envs) cprintf("[%08x] new env %08x\n", curenv ? curenv->env_id : 0, env->env_id);
    return 0;
}

int
env_alloc(struct Env **newenv_store, envid_t parent_id, enum EnvType type) {
    uint64_t flags = spin_lock_irqsave(&env_lock);
    int r = env_alloc_locked(newenv_store, parent_id, type);
    spin_unlock_irqrestore(&env_lock, flags);
    return r;
}

/* Pass the original ELF image to binary/size and bind all the symbols within
 * its loaded address space specified by image_start/image_end.
 */
static int
bind_functions(struct Env *env, uint8_t *binary, size_t size, uintptr_t image_start, uintptr_t image_end) {
    // LAB 3: Your code here:

    /* NOTE: find_function from kdebug.c should be used */


    struct Elf *eh = (struct Elf *) binary;
    struct Secthdr *sh = (struct Secthdr *)((uint8_t *)binary + eh->e_shoff);
    
    for (int i = 0; i < eh->e_shnum; ++i) {
        if (sh[i].sh_type != ELF_SHT_SYMTAB)
            continue;
        struct Elf64_Sym   *syms    = (struct Elf64_Sym *)((uint8_t *)binary + sh[i].sh_offset);
        size_t              nsyms   = sh[i].sh_size / sh[i].sh_entsize;
        char               *strtab  = (char *)binary + sh[sh[i].sh_link].sh_offset;
        for (size_t sym_idx = 0; sym_idx < nsyms; ++sym_idx) {
            struct Elf64_Sym *sym = &syms[sym_idx];

    
            if (ELF64_ST_TYPE(sym->st_info) != STT_OBJECT) continue;
            if (ELF64_ST_BIND(sym->st_info) != STB_GLOBAL) continue;
            if (sym->st_size != sizeof(uintptr_t)) continue;

            const char *name = strtab + sym->st_name; // NUL-terminated string

            uintptr_t kaddr = find_function(name);
            if (!kaddr) continue;

            if (sym->st_value < image_start) continue;
            if (sym->st_value + sizeof(uintptr_t) > image_end) continue;

            *(uintptr_t *)sym->st_value = kaddr;
        }
    }

    return 0;
}

/* Load an ELF image into the environment.  Called during environment
 * creation, before the environment may be scheduled. */
static int
load_icode(struct Env *env, uint8_t *binary, size_t size) {
    if (binary == NULL) return -E_INVALID_EXE;

    struct Elf *elf_header = (struct Elf *) binary;
    if (elf_header->e_magic != ELF_MAGIC) return -E_INVALID_EXE;
    if (elf_header->e_phentsize != sizeof(struct Proghdr)) return -E_INVALID_EXE;

    uintptr_t image_start = ~(uintptr_t)0, image_end = 0;

    struct Proghdr *program_headers = (struct Proghdr *) (binary + elf_header->e_phoff);
    for (uint64_t i = 0; i < elf_header->e_phnum; ++i) {
        struct Proghdr *ph = program_headers + i;
        if (!(ph->p_filesz <= ph->p_memsz)) return -E_INVALID_EXE;
        if (ph->p_type == ELF_PROG_LOAD) {
            memcpy((void *)ph->p_va, binary + ph->p_offset, ph->p_filesz);
            memset((void *)(ph->p_va + ph->p_filesz), 0, ph->p_memsz - ph->p_filesz);

            if (ph->p_va < image_start) image_start = ph->p_va;
            if (ph->p_va + ph->p_memsz > image_end) image_end = ph->p_va + ph->p_memsz;
        }
    }
    if (image_start >= image_end) return -E_INVALID_EXE;

    env->binary = binary;
    env->env_tf.tf_rip = elf_header->e_entry;

    return bind_functions(env, binary, size, image_start, image_end);
}

void
env_create(uint8_t *binary, size_t size, enum EnvType type) {
    struct Env *newenv;
    uint64_t flags = spin_lock_irqsave(&env_lock);
    int r = env_alloc_locked(&newenv, 0, type);
    if (r == 0) newenv->env_status = ENV_NOT_RUNNABLE;
    spin_unlock_irqrestore(&env_lock, flags);
    if (r < 0) panic("env_create: env_alloc failed: %i", r);

    int lr = load_icode(newenv, binary, size);
    if (lr < 0) panic("env_create: load_icode failed: %i", lr);

    flags = spin_lock_irqsave(&env_lock);
    newenv->env_status = ENV_RUNNABLE;
    spin_unlock_irqrestore(&env_lock, flags);
}

/* Free an environment.  The caller holds env_lock. */
void
env_free_locked(struct Env *env) {
    if (env->env_status == ENV_FREE)
        panic("env_free: double free of env %08x", env->env_id);
    if (trace_envs) cprintf("[%08x] free env %08x\n", curenv ? curenv->env_id : 0, env->env_id);

    env->env_status = ENV_FREE;
    env->env_cpu = -1;
    env->env_join_target = 0;
    env->env_link = env_free_list;
    if (env->env_link == env) panic("env_free: slot %ld linked to itself", (long)(env - envs));
    env_free_list = env;

    env_validate_free_list();
}

void
env_free(struct Env *env) {
    uint64_t flags = spin_lock_irqsave(&env_lock);
    env_free_locked(env);
    spin_unlock_irqrestore(&env_lock, flags);
}

/* Destroy an environment.  Only the current environment may be destroyed in
 * this kernel: there is no code path that tears down another CPU's thread.
 * The slot is freed only after the scheduler has switched away from the
 * dying env's stack (see sched_after_switch()). */
void
env_destroy(struct Env *env) {
    if (env == NULL) return;

    uint64_t flags = spin_lock_irqsave(&env_lock);
    bool current = (env == curenv);
    if (!current) {
        spin_unlock_irqrestore(&env_lock, flags);
        panic("env_destroy: env %08x is not the current env", env->env_id);
    }
    env->env_status = ENV_DYING;
    env->env_reap_pending = true;
    spin_unlock_irqrestore(&env_lock, flags);

    cli();
    sched_yield();
}

#ifdef CONFIG_KSPACE
/* Called by the sys_yield assembly stub.  It saves the caller's visible
 * context in curenv->env_tf and schedules another thread. */
_Noreturn void
csys_yield(uint64_t *saved_callee, uintptr_t rip, uintptr_t rsp) {
    if (!curenv) panic("csys_yield: curenv == NULL");

    struct Trapframe *tf = &curenv->env_tf;
    memset(tf, 0, sizeof(*tf));
    tf->tf_regs.reg_r15 = saved_callee[0];
    tf->tf_regs.reg_r14 = saved_callee[1];
    tf->tf_regs.reg_r13 = saved_callee[2];
    tf->tf_regs.reg_r12 = saved_callee[3];
    tf->tf_regs.reg_rbp = saved_callee[4];
    tf->tf_regs.reg_rbx = saved_callee[5];
    tf->tf_rip = rip;
    tf->tf_rsp = rsp;
    tf->tf_rflags = FL_IF;
    tf->tf_cs = GD_KT;
    tf->tf_ss = GD_KD;
    tf->tf_ds = GD_KD;
    tf->tf_es = GD_KD;

    sched_yield();
}

_Noreturn void
csys_exit(void) {
    if (!curenv) panic("csys_exit: curenv == NULL");
    env_destroy(curenv);
    /* env_destroy() only returns if the environment was not current; this
     * path is defensive. */
    sched_yield();
}
#endif
