#include <inc/assert.h>
#include <inc/stdio.h>
#include <inc/string.h>
#include <inc/x86.h>

#include <kern/cpu.h>
#include <kern/env.h>
#include <kern/kthread.h>
#include <kern/sched.h>
#include <kern/smptest.h>

/* Long enough for slow TCG runs, short enough that a broken barrier does not
 * hang the test forever.  The TSC is synchronised across vCPUs by QEMU. */
#define TEST_TIMEOUT_TSC (30ULL * 1000 * 1000 * 1000)

static int checks;
static int failures;

static void
check_result(const char *name, bool ok) {
    checks++;
    if (!ok) failures++;
    cprintf("[SMPTEST] %s: %s\n", name, ok ? "PASS" : "FAIL");
}

static bool
wait_mask(volatile uint32_t *mask, uint32_t want, uint64_t timeout) {
    uint64_t start = read_tsc();
    while ((__atomic_load_n(mask, __ATOMIC_RELAXED) & want) != want) {
        if (read_tsc() - start > timeout) return false;
        kthread_yield();
    }
    return true;
}

/* A reusable two-party barrier with a timeout. */
static volatile uint32_t barrier_count;
static volatile uint32_t barrier_generation;

static bool
barrier_wait(uint32_t total) {
    uint32_t generation = __atomic_load_n(&barrier_generation, __ATOMIC_RELAXED);
    if (__atomic_add_fetch(&barrier_count, 1, __ATOMIC_SEQ_CST) == total - 1) {
        __atomic_store_n(&barrier_count, 0, __ATOMIC_RELAXED);
        __atomic_add_fetch(&barrier_generation, 1, __ATOMIC_SEQ_CST);
        return true;
    }

    uint64_t start = read_tsc();
    while (__atomic_load_n(&barrier_generation, __ATOMIC_RELAXED) == generation) {
        if (read_tsc() - start > TEST_TIMEOUT_TSC) return false;
        pause();
    }
    return true;
}

struct affinity_ctx {
    volatile uint32_t cpu_mask;
    uint32_t iterations;
};

static void *
affinity_worker(void *arg) {
    struct affinity_ctx *ctx = arg;
    for (uint32_t i = 0; i < ctx->iterations; i++) {
        __atomic_fetch_or(&ctx->cpu_mask, 1u << cpu_index(), __ATOMIC_RELAXED);
    }
    return NULL;
}

struct free_ctx {
    volatile uint32_t cpu_mask;
    volatile uint32_t completed;
};

static void *
free_worker(void *arg) {
    struct free_ctx *ctx = arg;
    for (uint32_t i = 0; i < 200000; i++) {
        __atomic_fetch_or(&ctx->cpu_mask, 1u << cpu_index(), __ATOMIC_RELAXED);
        if ((i & 0x3FF) == 0) kthread_yield();
    }
    __atomic_add_fetch(&ctx->completed, 1, __ATOMIC_SEQ_CST);
    return NULL;
}

struct migration_ctx {
    volatile uint32_t cpu_mask;
    volatile uint32_t stop;
};

static void *
migration_worker(void *arg) {
    struct migration_ctx *ctx = arg;
    for (uint32_t i = 0; i < 50000000; i++) {
        if (__atomic_load_n(&ctx->stop, __ATOMIC_RELAXED)) break;
        __atomic_fetch_or(&ctx->cpu_mask, 1u << cpu_index(), __ATOMIC_RELAXED);
    }
    return NULL;
}

struct parallel_ctx {
    volatile uint32_t cpu_mask;
    volatile bool barrier_ok;
};

static void *
parallel_worker(void *arg) {
    struct parallel_ctx *ctx = arg;
    ctx->barrier_ok = barrier_wait(2);
    if (!ctx->barrier_ok) return NULL;

    __atomic_fetch_or(&ctx->cpu_mask, 1u << cpu_index(), __ATOMIC_RELAXED);
    /* Stay in the critical window long enough for the other CPU to observe
     * that both workers are running concurrently. */
    for (volatile uint32_t i = 0; i < 2000000; i++) pause();
    return NULL;
}

static void *
return_value_worker(void *arg) {
    return arg;
}

static void *
inner_worker(void *arg) {
    return (void *)(2 * (uintptr_t)arg);
}

static void *
outer_worker(void *arg) {
    (void)arg;
    envid_t tid1, tid2;
    void *value1 = NULL, *value2 = NULL;

    if (kthread_create(&tid1, inner_worker, (void *)10, "inner1") < 0) return (void *)1;
    if (kthread_create(&tid2, inner_worker, (void *)20, "inner2") < 0) return (void *)1;
    if (kthread_join(tid1, &value1) < 0) return (void *)1;
    if (kthread_join(tid2, &value2) < 0) return (void *)1;

    return (void *)((uintptr_t)value1 + (uintptr_t)value2);
}

static struct spinlock sync_lock = SPINLOCK_INITIALIZER("smptest");
static volatile uint64_t sync_locked;
static volatile uint64_t sync_atomic;

static void *
sync_worker(void *arg) {
    (void)arg;
    for (uint32_t i = 0; i < 20000; i++) {
        uint64_t flags = spin_lock_irqsave(&sync_lock);
        sync_locked++;
        spin_unlock_irqrestore(&sync_lock, flags);
        atomic_add64(&sync_atomic, 1);
    }
    return NULL;
}

static void
test_cpus(void) {
    check_result("at least two CPUs discovered", ncpu >= 2);
    check_result("all discovered CPUs online", ncpu_online == ncpu);

    uint32_t before[NCPU];
    for (uint32_t i = 0; i < ncpu; i++)
        before[i] = __atomic_load_n(&cpus[i].ticks, __ATOMIC_RELAXED);

    bool timers_ok = true;
    for (int round = 0; round < 100000; round++) {
        bool all = true;
        for (uint32_t i = 0; i < ncpu; i++) {
            uint32_t now = __atomic_load_n(&cpus[i].ticks, __ATOMIC_RELAXED);
            if (now - before[i] < 2) all = false;
        }
        if (all) break;
        if (round == 99999) timers_ok = false;
        kthread_yield();
    }
    check_result("local APIC timer ticks on every CPU", timers_ok);
}

static void
test_parallel(void) {
    if (ncpu < 2) {
        check_result("two threads run concurrently on two CPUs", false);
        return;
    }

    struct parallel_ctx ctx0 = {0}, ctx1 = {0};
    envid_t tid0, tid1;

    __atomic_store_n(&barrier_count, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&barrier_generation, 0, __ATOMIC_RELAXED);

    if (kthread_create_affinity(&tid0, parallel_worker, &ctx0, "par0", 1u << 0) < 0 ||
        kthread_create_affinity(&tid1, parallel_worker, &ctx1, "par1", 1u << 1) < 0) {
        check_result("two threads run concurrently on two CPUs", false);
        return;
    }

    void *value;
    kthread_join(tid0, &value);
    kthread_join(tid1, &value);

    bool ok = ctx0.barrier_ok && ctx1.barrier_ok &&
              ctx0.cpu_mask == (1u << 0) && ctx1.cpu_mask == (1u << 1);
    check_result("two threads run concurrently on two CPUs", ok);
}

static void
test_affinity(void) {
    if (ncpu < 2) {
        check_result("affinity pins a thread to one CPU", false);
        return;
    }

    struct affinity_ctx ctx0 = {0, 3000000};
    struct affinity_ctx ctx1 = {0, 3000000};
    envid_t tid0, tid1;
    void *value;

    kthread_create_affinity(&tid0, affinity_worker, &ctx0, "aff0", 1u << 0);
    kthread_create_affinity(&tid1, affinity_worker, &ctx1, "aff1", 1u << 1);
    kthread_join(tid0, &value);
    kthread_join(tid1, &value);

    check_result("affinity pins a thread to CPU 0",
                 __atomic_load_n(&ctx0.cpu_mask, __ATOMIC_RELAXED) == (1u << 0));
    check_result("affinity pins a thread to CPU 1",
                 __atomic_load_n(&ctx1.cpu_mask, __ATOMIC_RELAXED) == (1u << 1));
}

static void
test_free_start(void) {
#define NFREE 8
    if (ncpu < 2) {
        check_result("unbound threads start on several CPUs", false);
        return;
    }

    struct free_ctx ctx[NFREE];
    envid_t tid[NFREE];
    memset(ctx, 0, sizeof(ctx));

    for (int i = 0; i < NFREE; i++) {
        if (kthread_create(&tid[i], free_worker, &ctx[i], "free") < 0) {
            check_result("unbound threads start on several CPUs", false);
            return;
        }
    }

    uint32_t union_mask = 0;
    uint32_t completed = 0;
    void *value;
    for (int i = 0; i < NFREE; i++) {
        kthread_join(tid[i], &value);
        union_mask |= __atomic_load_n(&ctx[i].cpu_mask, __ATOMIC_RELAXED);
        completed += __atomic_load_n(&ctx[i].completed, __ATOMIC_RELAXED);
    }

    unsigned used = 0;
    for (unsigned i = 0; i < 32; i++) used += (union_mask >> i) & 1;

    check_result("unbound threads start on several CPUs", used >= 2);
    check_result("all unbound threads completed", completed == NFREE);
#undef NFREE
}

static void
test_migration(void) {
    if (ncpu < 2) {
        check_result("affinity change migrates a running thread", false);
        return;
    }

    struct migration_ctx ctx = {0};
    envid_t tid;
    void *value;

    if (kthread_create_affinity(&tid, migration_worker, &ctx, "migrate", 1u << 0) < 0) {
        check_result("affinity change migrates a running thread", false);
        return;
    }

    bool started_on_0 = wait_mask(&ctx.cpu_mask, 1u << 0, TEST_TIMEOUT_TSC);
    int r = kthread_setaffinity(tid, 1u << 1);
    bool moved_to_1 = wait_mask(&ctx.cpu_mask, 1u << 1, TEST_TIMEOUT_TSC);

    __atomic_store_n(&ctx.stop, 1, __ATOMIC_RELAXED);
    kthread_join(tid, &value);

    uint32_t mask = __atomic_load_n(&ctx.cpu_mask, __ATOMIC_RELAXED);
    check_result("affinity change migrates a running thread",
                 r == 0 && started_on_0 && moved_to_1 && (mask & 0x3) == 0x3);
}

static void
test_create_join(void) {
#define NRET 6
    envid_t tid[NRET];
    void *value;
    bool ok = true;

    for (int i = 0; i < NRET; i++) {
        tid[i] = 0;
        if (kthread_create(&tid[i], return_value_worker,
                           (void *)(uintptr_t)(100 + i), "ret") < 0) {
            cprintf("[SMPTEST] create/join: create %d failed\n", i);
            ok = false;
            break;
        }
    }
    for (int i = 0; i < NRET; i++) {
        if (tid[i] == 0) break;
        value = NULL;
        int jr = kthread_join(tid[i], &value);
        if (jr < 0 || value != (void *)(uintptr_t)(100 + i)) {
            struct Env *target = &envs[ENVX(tid[i])];
            cprintf("[SMPTEST] create/join detail: i=%d tid=%08x rc=%d value=%p want=%p "
                    "target_id=%08x status=%u cpu=%d fn=%p name=%s\n",
                    i, tid[i], jr, value, (void *)(uintptr_t)(100 + i),
                    target->env_id, target->env_status, target->env_cpu,
                    (void *)target->env_start_fn,
                    target->env_name ? target->env_name : "-");
            ok = false;
        }
    }
    check_result("create/join returns thread values", ok);
#undef NRET
}

static void
test_nested(void) {
    envid_t tid;
    void *value = NULL;
    bool ok = kthread_create(&tid, outer_worker, NULL, "outer") == 0 &&
              kthread_join(tid, &value) == 0 &&
              value == (void *)(uintptr_t)60;
    check_result("nested create/join from a thread", ok);
}

static void
test_synchronization(void) {
#define SYNC_THREADS (2 * NCPU)
    envid_t tid[SYNC_THREADS];
    void *value;
    bool created = true;

    __atomic_store_n(&sync_locked, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&sync_atomic, 0, __ATOMIC_RELAXED);

    for (int i = 0; i < SYNC_THREADS; i++) {
        if (kthread_create(&tid[i], sync_worker, NULL, "sync") < 0) {
            created = false;
            break;
        }
    }
    for (int i = 0; i < SYNC_THREADS && created; i++)
        kthread_join(tid[i], &value);

    uint64_t expected = (uint64_t)SYNC_THREADS * 20000;
    check_result("spinlock protects a shared counter",
                 created && __atomic_load_n(&sync_locked, __ATOMIC_RELAXED) == expected);
    check_result("atomic add is exact under contention",
                 created && __atomic_load_n(&sync_atomic, __ATOMIC_RELAXED) == expected);
#undef SYNC_THREADS
}

static void *
smptest_main(void *arg) {
    (void)arg;

    cprintf("\n[SMPTEST] ===== JOS SMP self-tests =====\n");
    cprintf("[SMPTEST] NCPU=%d discovered=%u online=%u\n", NCPU, ncpu, ncpu_online);

    test_cpus();
    test_parallel();
    test_affinity();
    test_free_start();
    test_migration();
    test_create_join();
    test_nested();
    test_synchronization();

    cprintf("[SMPTEST] RESULT: %s (%d/%d checks passed)\n",
            failures == 0 ? "PASS" : "FAIL", checks - failures, checks);

#if SMPTEST_QEMU_EXIT
    outl(0xf4, failures == 0 ? 0 : 1);
#endif

    kthread_exit(NULL);
}

void
smptest_start(void) {
#if SMP_TESTS
    envid_t tid;
    int r = kthread_create(&tid, smptest_main, NULL, "smptest");
    if (r < 0)
        cprintf("[SMPTEST] cannot create the test thread: %d\n", r);
#else
    cprintf("[SMPTEST] disabled (SMP_TESTS=0)\n");
#endif
}
