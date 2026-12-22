/* slices.h - ReelEdit's own picture work in bands of rows, through MLT's
 * slices (patches/mlt 0026): on MWC's cores when mwc.c has given MLT worker
 * threads there, on this thread alone otherwise (then one band, the whole).
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#ifndef RE_SLICES_H
#define RE_SLICES_H

/* fn(ctx, first, n) for bands of the n items (rows, columns) that together
   are all 0 .. count - 1, each band at least 16 long, at most one a thread.
   The bands must not write what another band reads or writes. */
void re_slices(int count, void (*fn)(void *ctx, int first, int n), void *ctx);
/* How many calls were shared between threads (more than one band), since the program started */
unsigned re_slices_shared(void);

#endif
