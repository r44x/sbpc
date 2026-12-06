/* Host threads, mutexes and condition variables (Win32 or POSIX), and a monotonic clock. */
#ifndef SBPC_CORE_THREAD_H
#define SBPC_CORE_THREAD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef _WIN32
typedef struct { void *p; } sbpc_mutex;          /* SRWLOCK */
typedef struct { void *p; } sbpc_cond;           /* CONDITION_VARIABLE */
typedef void *sbpc_thread;
#else
#include <pthread.h>
typedef pthread_mutex_t sbpc_mutex;
typedef pthread_cond_t sbpc_cond;
typedef pthread_t sbpc_thread;
#endif

void sbpc_mutex_init(sbpc_mutex *m);
void sbpc_mutex_lock(sbpc_mutex *m);
void sbpc_mutex_unlock(sbpc_mutex *m);
void sbpc_cond_init(sbpc_cond *c);
void sbpc_cond_wait(sbpc_cond *c, sbpc_mutex *m);
/* false on timeout */
bool sbpc_cond_wait_ns(sbpc_cond *c, sbpc_mutex *m, uint64_t ns);
void sbpc_cond_signal(sbpc_cond *c);
void sbpc_cond_broadcast(sbpc_cond *c);

bool sbpc_thread_start(sbpc_thread *t, void (*fn)(void *), void *arg, const char *name);
void sbpc_thread_join(sbpc_thread t);
void sbpc_sleep_ns(uint64_t ns);
void sbpc_yield(void);
/* Monotonic nanoseconds since the first call. */
uint64_t sbpc_now_ns(void);

#endif
