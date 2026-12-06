/* sbpc_parallel: every task runs exactly once per run, over many runs and task counts (uneven tasks). */
#include "core/thread.h"
#include "test.h"

#include <string.h>

#define MAXT 300
static int g_hits[MAXT];
static sbpc_mutex g_lock = SBPC_MUTEX_INIT;

static void count_task(void *ctx, int t)
{
    int *base = ctx;
    volatile unsigned spin = 0;
    for (unsigned k = 0; k < (unsigned)(t % 7) * 500u; k++) spin += k;   /* uneven tasks */
    sbpc_mutex_lock(&g_lock);
    g_hits[t] += *base;
    sbpc_mutex_unlock(&g_lock);
}

int main(void)
{
    static const int counts[] = {1, 2, 3, 8, 28, 29, 300};
    for (int run = 0; run < 200; run++) {
        int n = counts[run % 7], one = 1;
        memset(g_hits, 0, sizeof g_hits);
        sbpc_parallel(n, count_task, &one);
        for (int t = 0; t < MAXT; t++)
            CHECK(g_hits[t] == (t < n ? 1 : 0));
    }
    sbpc_parallel(0, count_task, NULL);   /* nothing to do: returns at once */
    TEST_DONE();
}
