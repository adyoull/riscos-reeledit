/* scale.c - part of a picture plane scaled into part of another (scale.h).
 *
 * Bilinear, in 8-bit fixed point: for each column of the destination, its
 * source column and weight worked out once; for each row, the two source
 * rows it falls between mixed into a row (NEON: re_neon_mix, neon.h), then
 * each destination pixel made from its two neighbours in that row.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "scale.h"
#include "neon.h"
#include "slices.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct scale_rows
{
    const uint8_t *src;
    int sh, sstride, dstride, x0, y0, n, lo, span;
    uint8_t *dst;
    const int32_t *xi;
    const uint16_t *xw;
    double oy, fy;
    size_t row_size; /* (a band's mixed row: sw + 16) */
};

/* (rows y0 + first .. y0 + first + count - 1 of the destination: bands of them, slices.h, each with a mixed row
   of its own) */
static void scale_rows(void *ctx, int first, int count)
{
    const struct scale_rows *c = ctx;
    uint8_t *row = malloc(c->row_size);
    if (!row)
        return;
    const uint8_t *src = c->src;
    int sh = c->sh, sstride = c->sstride, lo = c->lo, span = c->span, n = c->n;
    for (int y = c->y0 + first; y < c->y0 + first + count; y++) {
        double sy = (y + 0.5 - c->oy) * c->fy - 0.5;
        if (sy < 0)
            sy = 0;
        if (sy > sh - 1)
            sy = sh - 1;
        int iy = (int) sy, w = (int) lround((sy - iy) * 256);
        if (w == 256) {
            iy++;
            w = 0;
        }
        if (iy >= sh - 1) {
            iy = sh - 1;
            w = 0;
        }
        const uint8_t *a = src + (size_t) iy * sstride + lo, *b = w ? a + sstride : a;
        if (!w)
            memcpy(row, a, span);
        else if (!re_neon_mix(a, b, row, span, w))
            for (int x = 0; x < span; x++)
                row[x] = (uint8_t) ((a[x] * (256 - w) + b[x] * w + 128) >> 8);
        row[span] = row[span - 1]; /* (one past: read with a weight of 0) */
        uint8_t *out = c->dst + (size_t) y * c->dstride + c->x0;
        const int32_t *xi = c->xi;
        const uint16_t *xw = c->xw;
        if (!re_neon_row(row, xi, xw, out, n))
            for (int i = 0; i < n; i++)
                out[i] = (uint8_t) ((row[xi[i]] * (256 - xw[i]) + row[xi[i] + 1] * xw[i] + 128) >> 8);
    }
    free(row);
}

int re_scale_plane(const uint8_t *src, int sw, int sh, int sstride, uint8_t *dst, int dstride, int x0, int y0,
                   int x1, int y1, double ox, double oy, double fx, double fy)
{
    int n = x1 - x0;
    if (n <= 0 || y1 <= y0 || sw < 1 || sh < 1)
        return 0;
    int32_t *xi = malloc(sizeof(int32_t) * n);
    uint16_t *xw = malloc(sizeof(uint16_t) * n);
    uint8_t *row = malloc((size_t) sw + 16); /* (a test that the bands' rows can be had: freed before them) */
    if (!xi || !xw || !row) {
        free(xi);
        free(xw);
        free(row);
        return -1;
    }
    /* (the columns: the source's span they use, lo..hi) */
    int lo = sw, hi = 0;
    for (int i = 0; i < n; i++) {
        double sx = (x0 + i + 0.5 - ox) * fx - 0.5;
        if (sx < 0)
            sx = 0;
        if (sx > sw - 1)
            sx = sw - 1;
        int ix = (int) sx, w = (int) lround((sx - ix) * 256);
        if (w == 256) {
            ix++;
            w = 0;
        }
        if (ix >= sw - 1) { /* (the last column: no pixel after it) */
            ix = sw - 1;
            w = 0;
        }
        xi[i] = ix;
        xw[i] = (uint16_t) w;
        if (ix < lo)
            lo = ix;
        if (ix + (w ? 1 : 0) > hi)
            hi = ix + (w ? 1 : 0);
    }
    for (int i = 0; i < n; i++) /* (indices into the mixed row, which starts at lo) */
        xi[i] -= lo;
    int span = hi - lo + 1;
    free(row);
    struct scale_rows c = {src, sh, sstride, dstride, x0, y0, n, lo, span, dst, xi, xw, oy, fy, (size_t) sw + 16};
    re_slices(y1 - y0, scale_rows, &c);
    free(xi);
    free(xw);
    return 0;
}

/* A plane halved (rounded 2x2 means; or along one way only): nw x nh */
static uint8_t *halved(const uint8_t *src, int sw, int sh, int hx, int hy, int *nw, int *nh)
{
    int w = hx ? sw / 2 : sw, h = hy ? sh / 2 : sh;
    uint8_t *out = malloc((size_t) w * h);
    if (!out)
        return NULL;
    for (int y = 0; y < h; y++) {
        const uint8_t *a = src + (size_t) (hy ? 2 * y : y) * sw, *b = hy ? a + sw : a;
        uint8_t *o = out + (size_t) y * w;
        if (hx)
            for (int x = 0; x < w; x++)
                o[x] = (uint8_t) ((a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2);
        else
            for (int x = 0; x < w; x++)
                o[x] = (uint8_t) ((a[x] + b[x] + 1) >> 1);
    }
    *nw = w;
    *nh = h;
    return out;
}

int re_scale_fit(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh)
{
    uint8_t *tmp = NULL;
    while ((sw >= 2 * dw && sw >= 2) || (sh >= 2 * dh && sh >= 2)) {
        int nw, nh;
        uint8_t *h = halved(src, sw, sh, sw >= 2 * dw && sw >= 2, sh >= 2 * dh && sh >= 2, &nw, &nh);
        free(tmp);
        if (!h)
            return -1;
        tmp = h;
        src = h;
        sw = nw;
        sh = nh;
    }
    int r = re_scale_plane(src, sw, sh, sw, dst, dw, 0, 0, dw, dh, 0, 0, (double) sw / dw, (double) sh / dh);
    free(tmp);
    return r;
}
