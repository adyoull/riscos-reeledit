/* slices.c - bands of rows through MLT's slices (slices.h).
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "slices.h"

#include <framework/mlt_slices.h>

struct band
{
    void (*fn)(void *ctx, int first, int n);
    void *ctx;
    int count;
};

static int one(int id, int idx, int jobs, void *cookie)
{
    struct band *b = cookie;
    int first, n = mlt_slices_size_slice(jobs, idx, b->count, &first);
    (void) id;
    if (n > 0)
        b->fn(b->ctx, first, n);
    return 0;
}

static unsigned shared;

void re_slices(int count, void (*fn)(void *ctx, int first, int n), void *ctx)
{
    if (count <= 0)
        return;
    int jobs = count / 16, threads = mlt_slices_count_normal();
    if (jobs > threads)
        jobs = threads;
    if (jobs <= 1) {
        fn(ctx, 0, count); /* (one thread, or too little to share: as it always was) */
        return;
    }
    struct band b = {fn, ctx, count};
    shared++;
    mlt_slices_run_normal(jobs, one, &b);
}

unsigned re_slices_shared(void)
{
    return shared;
}
