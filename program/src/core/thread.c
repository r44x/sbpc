#include "core/thread.h"

#include <stdlib.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void sbpc_mutex_init(sbpc_mutex *m) { InitializeSRWLock((PSRWLOCK)m); }
void sbpc_mutex_lock(sbpc_mutex *m) { AcquireSRWLockExclusive((PSRWLOCK)m); }
void sbpc_mutex_unlock(sbpc_mutex *m) { ReleaseSRWLockExclusive((PSRWLOCK)m); }
void sbpc_cond_init(sbpc_cond *c) { InitializeConditionVariable((PCONDITION_VARIABLE)c); }
void sbpc_cond_wait(sbpc_cond *c, sbpc_mutex *m) { SleepConditionVariableSRW((PCONDITION_VARIABLE)c, (PSRWLOCK)m, INFINITE, 0); }

bool sbpc_cond_wait_ns(sbpc_cond *c, sbpc_mutex *m, uint64_t ns)
{
    DWORD ms = (DWORD)(ns / 1000000 > 0x7FFFFFFF ? 0x7FFFFFFF : ns / 1000000);
    return SleepConditionVariableSRW((PCONDITION_VARIABLE)c, (PSRWLOCK)m, ms, 0) || GetLastError() != ERROR_TIMEOUT;
}

void sbpc_cond_signal(sbpc_cond *c) { WakeConditionVariable((PCONDITION_VARIABLE)c); }
void sbpc_cond_broadcast(sbpc_cond *c) { WakeAllConditionVariable((PCONDITION_VARIABLE)c); }

typedef struct {
    void (*fn)(void *);
    void *arg;
} start_info;

static DWORD WINAPI thread_entry(LPVOID p)
{
    start_info s = *(start_info *)p;
    free(p);
    s.fn(s.arg);
    return 0;
}

bool sbpc_thread_start(sbpc_thread *t, void (*fn)(void *), void *arg, const char *name)
{
    start_info *s = malloc(sizeof *s);
    HANDLE h;
    (void)name;
    if (!s)
        return false;
    s->fn = fn;
    s->arg = arg;
    /* 64 MiB reserved (committed as used): recompiled code nests a C call per guest call */
    h = CreateThread(NULL, 64u << 20, thread_entry, s, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!h) {
        free(s);
        return false;
    }
    *t = h;
    return true;
}

void sbpc_thread_join(sbpc_thread t)
{
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
}

void sbpc_sleep_ns(uint64_t ns) { Sleep((DWORD)(ns / 1000000)); }
void sbpc_yield(void) { SwitchToThread(); }

int sbpc_cpu_count(void)
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return si.dwNumberOfProcessors > 0 ? (int)si.dwNumberOfProcessors : 1;
}

uint64_t sbpc_now_ns(void)
{
    static LARGE_INTEGER freq, start;
    LARGE_INTEGER now;
    if (!freq.QuadPart) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
    }
    QueryPerformanceCounter(&now);
    return (uint64_t)((now.QuadPart - start.QuadPart) / freq.QuadPart * 1000000000ll +
                      (now.QuadPart - start.QuadPart) % freq.QuadPart * 1000000000ll / freq.QuadPart);
}

#else
#include <errno.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>

void sbpc_mutex_init(sbpc_mutex *m) { pthread_mutex_init(m, NULL); }
void sbpc_mutex_lock(sbpc_mutex *m) { pthread_mutex_lock(m); }
void sbpc_mutex_unlock(sbpc_mutex *m) { pthread_mutex_unlock(m); }

void sbpc_cond_init(sbpc_cond *c)
{
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(c, &a);
    pthread_condattr_destroy(&a);
}

void sbpc_cond_wait(sbpc_cond *c, sbpc_mutex *m) { pthread_cond_wait(c, m); }

bool sbpc_cond_wait_ns(sbpc_cond *c, sbpc_mutex *m, uint64_t ns)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ns += (uint64_t)ts.tv_nsec;
    ts.tv_sec += (time_t)(ns / 1000000000u);
    ts.tv_nsec = (long)(ns % 1000000000u);
    return pthread_cond_timedwait(c, m, &ts) != ETIMEDOUT;
}

void sbpc_cond_signal(sbpc_cond *c) { pthread_cond_signal(c); }
void sbpc_cond_broadcast(sbpc_cond *c) { pthread_cond_broadcast(c); }

typedef struct {
    void (*fn)(void *);
    void *arg;
} start_info;

static void *thread_entry(void *p)
{
    start_info s = *(start_info *)p;
    free(p);
    s.fn(s.arg);
    return NULL;
}

bool sbpc_thread_start(sbpc_thread *t, void (*fn)(void *), void *arg, const char *name)
{
    start_info *s = malloc(sizeof *s);
    (void)name;
    if (!s)
        return false;
    s->fn = fn;
    s->arg = arg;
    {
        pthread_attr_t a;
        int rc;
        pthread_attr_init(&a);
        pthread_attr_setstacksize(&a, 64u << 20);   /* recompiled code nests a C call per guest call */
        rc = pthread_create(t, &a, thread_entry, s);
        pthread_attr_destroy(&a);
        if (rc != 0) {
            free(s);
            return false;
        }
    }
    return true;
}

void sbpc_thread_join(sbpc_thread t) { pthread_join(t, NULL); }

void sbpc_sleep_ns(uint64_t ns)
{
    struct timespec ts = {(time_t)(ns / 1000000000u), (long)(ns % 1000000000u)};
    nanosleep(&ts, NULL);
}

void sbpc_yield(void) { sched_yield(); }

int sbpc_cpu_count(void)
{
#ifdef _SC_NPROCESSORS_ONLN
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
#else
    return 1;
#endif
}

uint64_t sbpc_now_ns(void)
{
    static struct timespec start;
    struct timespec now;
    if (!start.tv_sec && !start.tv_nsec)
        clock_gettime(CLOCK_MONOTONIC, &start);
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)(now.tv_sec - start.tv_sec) * 1000000000u + (uint64_t)now.tv_nsec - (uint64_t)start.tv_nsec;
}
#endif

/* ---- sbpc_parallel: a pool of workers that wait for a run's tasks ---------------------------------------- */

#define POOL_MAX 15
static sbpc_mutex g_pool_turn = SBPC_MUTEX_INIT;   /* one run at a time */
static sbpc_mutex g_pool_m = SBPC_MUTEX_INIT;      /* the run's state below */
static sbpc_cond g_pool_go = SBPC_COND_INIT, g_pool_done = SBPC_COND_INIT;
static int g_pool_workers = -1;                    /* -1: not started yet */
static unsigned g_pool_gen;                        /* bumped by every run */
static void (*g_pool_fn)(void *, int);
static void *g_pool_ctx;
static int g_pool_next, g_pool_tasks, g_pool_busy;

/* With g_pool_m held: takes the run's tasks until none are left (unlocked while one runs). */
static void pool_take(void)
{
    while (g_pool_next < g_pool_tasks) {
        void (*fn)(void *, int) = g_pool_fn;
        void *ctx = g_pool_ctx;
        int t = g_pool_next++;
        sbpc_mutex_unlock(&g_pool_m);
        fn(ctx, t);
        sbpc_mutex_lock(&g_pool_m);
    }
}

static void pool_worker(void *arg)
{
    unsigned seen = 0;
    (void)arg;
    sbpc_mutex_lock(&g_pool_m);
    for (;;) {
        while (g_pool_gen == seen)
            sbpc_cond_wait(&g_pool_go, &g_pool_m);
        seen = g_pool_gen;
        g_pool_busy++;
        pool_take();
        if (--g_pool_busy == 0)
            sbpc_cond_broadcast(&g_pool_done);
    }
}

void sbpc_parallel(int tasks, void (*fn)(void *ctx, int task), void *ctx)
{
    if (tasks <= 0)
        return;
    sbpc_mutex_lock(&g_pool_turn);
    sbpc_mutex_lock(&g_pool_m);
    if (g_pool_workers < 0) {   /* the caller works too: one worker fewer than processors */
        int want = sbpc_cpu_count() - 1;
        sbpc_thread t;
        g_pool_workers = 0;
        if (want > POOL_MAX) want = POOL_MAX;
        while (g_pool_workers < want && sbpc_thread_start(&t, pool_worker, NULL, "pool"))
            g_pool_workers++;
    }
    if (g_pool_workers == 0 || tasks == 1) {
        sbpc_mutex_unlock(&g_pool_m);
        for (int i = 0; i < tasks; i++) fn(ctx, i);
        sbpc_mutex_unlock(&g_pool_turn);
        return;
    }
    g_pool_fn = fn;
    g_pool_ctx = ctx;
    g_pool_tasks = tasks;
    g_pool_next = 0;
    g_pool_gen++;
    sbpc_cond_broadcast(&g_pool_go);
    g_pool_busy++;
    pool_take();
    g_pool_busy--;
    while (g_pool_busy > 0)   /* workers still finishing their last task */
        sbpc_cond_wait(&g_pool_done, &g_pool_m);
    sbpc_mutex_unlock(&g_pool_m);
    sbpc_mutex_unlock(&g_pool_turn);
}
