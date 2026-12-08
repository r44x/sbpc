/* Runs guest code: recompiled functions where they exist, the interpreter everywhere else. */
#ifndef SBPC_RUNTIME_DISPATCH_H
#define SBPC_RUNTIME_DISPATCH_H

#include "sh2/sbpc_rt.h"

#include <stdbool.h>

#define RT_HOT_SLOTS 256
#define RT_MAX_MODULES 8

typedef struct {
    sbpc_entry *entries;   /* sorted by addr, merged from all loaded modules */
    const sbpc_module *modules[RT_MAX_MODULES];   /* loaded modules, in load order (names, disc hash) */
    int module_count;
    /* where the interpreter runs: 256-byte blocks (addr) and their instruction counts, an approximate
     * top list (a busy block takes over a slot whose count ran down); cleared by rt_hot_reset */
    uint32_t hot_addr[RT_HOT_SLOTS], hot_count[RT_HOT_SLOTS];
    int count;
    uint64_t interp_steps; /* instructions run by the interpreter */
    uint64_t native_calls; /* entries into recompiled code */
    uint64_t code_mismatches; /* recompiled functions skipped because memory holds other code */
    /* Optional: handles addresses that aren't real code (the BIOS replacement). Returns 1 if
     * it dealt with s->pc. */
    int (*hle)(sh2_state *s);
    void (*probe)(sh2_state *s);  /* developer hook: called before each step when set */
    /* Optional: game functions replaced at run time (extra characters). Returns 1 if it ran s->pc. */
    int (*override)(sh2_state *s);
    void (*on_interp)(sh2_state *s); /* developer hook: called before each interpreted instruction */
    void (*idle)(sh2_state *s);   /* optional: sbpc_rt.idle (the game waiting with nothing to do) */
} rt_dispatch;

void rt_dispatch_init(rt_dispatch *d);
void rt_dispatch_free(rt_dispatch *d);
/* Adds a module's entry points (later modules win on duplicate addresses). */
bool rt_dispatch_add(rt_dispatch *d, const sbpc_module *m);
sbpc_fn rt_dispatch_find(const rt_dispatch *d, uint32_t addr);
/* The busiest interpreted blocks since the last reset, most first: fills up to max (address, count) pairs. */
int rt_hot_top(const rt_dispatch *d, uint32_t *addr, uint32_t *count, int max);
void rt_hot_reset(rt_dispatch *d);

/* Code-check epoch: bump it whenever guest code may have changed (each frame, after DMA/loads). */
void rt_bump_epoch(void);
uint32_t rt_epoch(void);

/* The table handed to generated modules. */
const sbpc_rt *rt_api(void);

/* Runs s (with s->dispatch set) until the time slice ends or the CPU sleeps. */
void rt_run(sh2_state *s);
/* Runs until s->pc == stop or the time slice ends. */
void rt_run_until(sh2_state *s, uint32_t stop);

#endif
