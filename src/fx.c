/* fx.c - more of effect.c's special effects: ReelEdit's own picture
 * filters, each working on the picture in yuv420p (whatever form is asked
 * for: mlt_frame_get_image turns it into that afterwards).
 *   reeledit_blur      softened: a box blur three times over (near a
 *                      Gaussian), its radius 1/120 of the picture's height,
 *                      done at half size (a quarter of the sums)
 *   reeledit_sharpen   the luma pushed away from a 3x3 blur of itself
 *                      (an unsharp mask, "amount" 1 as standard)
 *   reeledit_vignette  the edges darkened: from 45% of the way to a corner
 *                      out, down to 35% at the corners, the colour with it
 *   reeledit_mirror    turned left for right
 *   reeledit_border    a white frame, 1/30 of the picture's height wide
 * Each is the same at any size the picture is asked for (a preview's or an
 * export's), so a preview looks as the export will.
 *
 * Shotcut doesn't know these: it leaves them out.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project.h"
#include "slices.h"

#include <stdlib.h>
#include <string.h>

const char *const re_fx_services[RE_FX] = {"reeledit_blur", "reeledit_sharpen", "reeledit_vignette",
                                           "reeledit_mirror", "reeledit_border"};

/* The blur's work comes in bands (slices.h: on MWC's cores, when it's
 * there): rows for the passes along the rows and for the scaling down and
 * up, columns (each band with its own share of the sums) for the passes
 * down the columns. No band touches another's pixels, so the picture is the
 * same to the bit however many there are. */
struct blur_s
{
    const uint8_t *src;
    uint8_t *dst;
    int w, h, r;
    unsigned *sums, inv;
    /* (scaling) */
    uint8_t *p, *small;
    int sw, sh;
    const int *x0, *wx;
};

/* One pass of a box blur of radius r along rows first .. first + n - 1 of
 * a w x h plane, from src to dst (the edge pixel standing in for what's past it) */
static void box_rows(void *ctx, int first, int n)
{
    const struct blur_s *b = ctx;
    int w = b->w, r = b->r;
    for (int y = first; y < first + n; y++) {
        const uint8_t *s = b->src + (size_t) y * w;
        uint8_t *d = b->dst + (size_t) y * w;
        unsigned sum = s[0] * (unsigned) (r + 1);
        for (int k = 1; k <= r; k++)
            sum += s[k < w ? k : w - 1];
        for (int x = 0; x < w; x++) {
            d[x] = (uint8_t) ((sum * b->inv + (1u << 15)) >> 16);
            int out = x - r, in = x + r + 1;
            sum += s[in < w ? in : w - 1] - s[out > 0 ? out : 0];
        }
    }
}

/* The same down columns x0 .. x0 + n - 1, a row at a time (the plane read
 * in order: each column's sum kept in sums[x]) */
static void box_cols(void *ctx, int x0, int n)
{
    const struct blur_s *b = ctx;
    int w = b->w, h = b->h, r = b->r, x1 = x0 + n;
    unsigned *sums = b->sums;
    const uint8_t *src = b->src;
    for (int x = x0; x < x1; x++)
        sums[x] = src[x] * (unsigned) (r + 1);
    for (int k = 1; k <= r; k++) {
        const uint8_t *row = src + (size_t) (k < h ? k : h - 1) * w;
        for (int x = x0; x < x1; x++)
            sums[x] += row[x];
    }
    for (int y = 0; y < h; y++) {
        uint8_t *d = b->dst + (size_t) y * w;
        for (int x = x0; x < x1; x++)
            d[x] = (uint8_t) ((sums[x] * b->inv + (1u << 15)) >> 16);
        int out = y - r, in = y + r + 1;
        const uint8_t *ri = src + (size_t) (in < h ? in : h - 1) * w, *ro = src + (size_t) (out > 0 ? out : 0) * w;
        for (int x = x0; x < x1; x++)
            sums[x] += ri[x] - ro[x];
    }
}

/* A plane blurred in place, times passes (scratch: tmp of its size, sums of its width) */
static void blur_plane(uint8_t *p, uint8_t *tmp, unsigned *sums, int w, int h, int r, int passes)
{
    if (r < 1 || w < 1 || h < 1)
        return;
    struct blur_s b = {.w = w, .h = h, .r = r, .sums = sums, .inv = (1u << 16) / (unsigned) (2 * r + 1)};
    for (int k = 0; k < passes; k++) {
        b.src = p, b.dst = tmp;
        re_slices(h, box_rows, &b);
        b.src = tmp, b.dst = p;
        re_slices(w, box_cols, &b);
    }
}

/* (rows y0 .. y0 + n - 1 of the small plane: each the average of 2x2 of the picture's) */
static void halve(void *ctx, int y0, int n)
{
    const struct blur_s *b = ctx;
    int w = b->w, h = b->h, sw = b->sw;
    for (int y = y0; y < y0 + n; y++) {
        const uint8_t *a = b->p + (size_t) (2 * y) * w, *c = b->p + (size_t) (2 * y + 1 < h ? 2 * y + 1 : 2 * y) * w;
        uint8_t *d = b->small + (size_t) y * sw;
        for (int x = 0; x < sw; x++) {
            int x1 = 2 * x + 1 < w ? 2 * x + 1 : 2 * x;
            d[x] = (uint8_t) ((a[2 * x] + a[x1] + c[2 * x] + c[x1] + 2) >> 2);
        }
    }
}

/* (rows y0 .. y0 + n - 1 of the picture, back up: each pixel between the two small ones about it, in 1/256s) */
static void double_up(void *ctx, int y0, int n)
{
    const struct blur_s *b = ctx;
    int w = b->w, sw = b->sw, sh = b->sh;
    const int *x0 = b->x0, *wx = b->wx;
    for (int y = y0; y < y0 + n; y++) {
        int f = y * 128 - 64;
        f = f < 0 ? 0 : f;
        int yy = f >> 8 < sh - 1 ? f >> 8 : sh - 1, wy = yy < sh - 1 ? f & 255 : 0;
        const uint8_t *a = b->small + (size_t) yy * sw, *c = b->small + (size_t) (yy < sh - 1 ? yy + 1 : yy) * sw;
        uint8_t *d = b->p + (size_t) y * w;
        for (int x = 0; x < w; x++) {
            int i = x0[x], j = i < sw - 1 ? i + 1 : i;
            int top = a[i] * (256 - wx[x]) + a[j] * wx[x], bottom = c[i] * (256 - wx[x]) + c[j] * wx[x];
            d[x] = (uint8_t) ((top * (256 - wy) + bottom * wy + (1 << 15)) >> 16);
        }
    }
}

/* A plane blurred at half its size (a wide blur loses nothing by it, and
 * costs a quarter): averaged down 2x2, blurred, and drawn back up between
 * its pixels */
static void blur_half(uint8_t *p, int w, int h, int r, int passes)
{
    int sw = (w + 1) / 2, sh = (h + 1) / 2;
    uint8_t *small = malloc((size_t) sw * sh * 2);
    unsigned *sums = malloc(sizeof(unsigned) * (size_t) (sw > w ? sw : w));
    int *x0 = malloc(sizeof(int) * (size_t) w * 2), *wx = x0 ? x0 + w : NULL;
    if (!small || !sums || !x0) {
        free(small), free(sums), free(x0);
        return;
    }
    struct blur_s b = {.w = w, .h = h, .p = p, .small = small, .sw = sw, .sh = sh, .x0 = x0, .wx = wx};
    re_slices(sh, halve, &b);
    blur_plane(small, small + (size_t) sw * sh, sums, sw, sh, r, passes);
    for (int x = 0; x < w; x++) {
        int f = x * 128 - 64; /* (its middle, in small pixels x 256) */
        f = f < 0 ? 0 : f;
        x0[x] = f >> 8 < sw - 1 ? f >> 8 : sw - 1;
        wx[x] = x0[x] < sw - 1 ? f & 255 : 0;
    }
    re_slices(h, double_up, &b);
    free(small), free(sums), free(x0);
}

static int clampi(int v, int lo, int hi);

/* The other effects' bands (slices.h): rows of each plane */
struct fx_rows
{
    uint8_t *y, *u, *v;
    const uint8_t *soft;
    int w, h, cw, ch, a;
    const int *dx, *dy;
    const uint16_t *f;
};

static void sharpen_rows(void *ctx, int j0, int n)
{
    const struct fx_rows *c = ctx;
    for (size_t i = (size_t) j0 * c->w; i < (size_t) (j0 + n) * c->w; i++)
        c->y[i] = (uint8_t) clampi(c->y[i] + (((c->y[i] - c->soft[i]) * c->a) >> 8), 16, 235);
}

/* (luma rows j0 .. j0 + n - 1, and the chroma rows of the even ones among them) */
static void vignette_rows(void *ctx, int j0, int n)
{
    const struct fx_rows *c = ctx;
    const int *dx = c->dx, *dy = c->dy;
    const uint16_t *f = c->f;
    int w = c->w, h = c->h, cw = c->cw;
    for (int j = j0; j < j0 + n; j++) {
        uint8_t *row = c->y + (size_t) j * w;
        for (int i = 0; i < w; i++) {
            int d = dx[i] + dy[j];
            row[i] = (uint8_t) (16 + (((row[i] - 16) * f[d > 1024 ? 1024 : d]) >> 8));
        }
        if (j & 1 || j / 2 >= c->ch)
            continue;
        int cj = j / 2;
        for (int i = 0; i < cw; i++) {
            int d = dx[i * 2 < w ? i * 2 : w - 1] + dy[cj * 2 < h ? cj * 2 : h - 1];
            int k = f[d > 1024 ? 1024 : d];
            size_t at = (size_t) cj * cw + i;
            c->u[at] = (uint8_t) (128 + (((c->u[at] - 128) * k) >> 8));
            c->v[at] = (uint8_t) (128 + (((c->v[at] - 128) * k) >> 8));
        }
    }
}

static void mirror_row(uint8_t *row, int w)
{
    for (int a = 0, b = w - 1; a < b; a++, b--) {
        uint8_t t = row[a];
        row[a] = row[b];
        row[b] = t;
    }
}

static void mirror_rows(void *ctx, int j0, int n)
{
    const struct fx_rows *c = ctx;
    for (int j = j0; j < j0 + n; j++) {
        mirror_row(c->y + (size_t) j * c->w, c->w);
        if (j & 1 || j / 2 >= c->ch)
            continue;
        mirror_row(c->u + (size_t) (j / 2) * c->cw, c->cw);
        mirror_row(c->v + (size_t) (j / 2) * c->cw, c->cw);
    }
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

void re_fx_apply(int kind, uint8_t *p, int w, int h, double amount)
{
    int cw = w / 2, ch = h / 2;
    uint8_t *y = p, *u = p + (size_t) w * h, *v = u + (size_t) cw * ch;
    if (kind == RE_FX_BLUR) {
        /* (at half size: the luma's radius in half-size pixels, the
           chroma's at a quarter) */
        int r = (int) (h / 240.0 * amount + 0.5);
        r = r < 1 ? 1 : r;
        blur_half(y, w, h, r, 3);
        blur_half(u, cw, ch, (r + 1) / 2, 2);
        blur_half(v, cw, ch, (r + 1) / 2, 2);
    } else if (kind == RE_FX_SHARPEN) {
        uint8_t *soft = malloc((size_t) w * h * 2);
        unsigned *sums = malloc(sizeof(unsigned) * (size_t) w);
        if (!soft || !sums) {
            free(soft), free(sums);
            return;
        }
        memcpy(soft, y, (size_t) w * h);
        blur_plane(soft, soft + (size_t) w * h, sums, w, h, 1, 1);
        free(sums);
        struct fx_rows c = {.y = y, .soft = soft, .w = w, .h = h, .a = (int) (amount * 256)};
        re_slices(h, sharpen_rows, &c);
        free(soft);
    } else if (kind == RE_FX_VIGNETTE) {
        /* d2: the distance from the middle squared, 1 at the corners, in 1/1024s */
        int *dx = malloc(sizeof(int) * (size_t) (w + h)), *dy = dx ? dx + w : NULL;
        if (!dx)
            return;
        double hw = w / 2.0, hh = h / 2.0;
        for (int i = 0; i < w; i++)
            dx[i] = (int) (512 * ((i + 0.5 - hw) / hw) * ((i + 0.5 - hw) / hw));
        for (int j = 0; j < h; j++)
            dy[j] = (int) (512 * ((j + 0.5 - hh) / hh) * ((j + 0.5 - hh) / hh));
        /* the factor (of 256) by d2: 1 inside 0.45 of the way, then down
           smoothly to 1 - 0.65 x amount at the corners */
        uint16_t f[1025];
        for (int d = 0; d <= 1024; d++) {
            double t = (d / 1024.0 - 0.45 * 0.45) / (1 - 0.45 * 0.45);
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            double k = 1 - 0.65 * amount * t * t * (3 - 2 * t);
            f[d] = (uint16_t) (256 * (k < 0 ? 0 : k) + 0.5);
        }
        struct fx_rows c = {y, u, v, NULL, w, h, cw, ch, 0, dx, dy, f};
        re_slices(h, vignette_rows, &c);
        free(dx);
    } else if (kind == RE_FX_MIRROR) {
        struct fx_rows c = {.y = y, .u = u, .v = v, .w = w, .h = h, .cw = cw, .ch = ch};
        re_slices(h, mirror_rows, &c);
    } else if (kind == RE_FX_BORDER) {
        int b = (int) (h / 30.0 * amount + 0.5) & ~1;
        b = b < 2 ? 2 : b;
        for (int j = 0; j < h; j++) {
            uint8_t *row = y + (size_t) j * w;
            if (j < b || j >= h - b)
                memset(row, 235, (size_t) w);
            else {
                memset(row, 235, (size_t) (b < w ? b : w));
                if (w > b)
                    memset(row + w - b, 235, (size_t) b);
            }
        }
        int cb = b / 2;
        for (int j = 0; j < ch; j++) {
            for (int k = 0; k < 2; k++) {
                uint8_t *row = (k ? v : u) + (size_t) j * cw;
                if (j < cb || j >= ch - cb)
                    memset(row, 128, (size_t) cw);
                else {
                    memset(row, 128, (size_t) (cb < cw ? cb : cw));
                    if (cw > cb)
                        memset(row + cw - cb, 128, (size_t) cb);
                }
            }
        }
    }
}

static int get_image(mlt_frame frame, uint8_t **image, mlt_image_format *format, int *width, int *height,
                     int writable)
{
    (void) writable;
    mlt_filter filter = mlt_frame_pop_service(frame);
    mlt_properties fp = MLT_FILTER_PROPERTIES(filter);
    int kind = mlt_properties_get_int(fp, "_reeledit_fx");
    double amount = mlt_properties_get(fp, "amount") ? mlt_properties_get_double(fp, "amount") : 1.0;
    *format = mlt_image_yuv420p;
    int err = mlt_frame_get_image(frame, image, format, width, height, 1);
    if (err || !*image || *format != mlt_image_yuv420p || *width < 2 || *height < 2)
        return err;
    re_fx_apply(kind, *image, *width, *height, amount);
    return 0;
}

static mlt_frame process(mlt_filter filter, mlt_frame frame)
{
    mlt_frame_push_service(frame, filter);
    mlt_frame_push_get_image(frame, get_image);
    return frame;
}

static mlt_filter fx_init(mlt_profile profile, mlt_service_type type, const char *id, char *arg)
{
    (void) profile;
    (void) type;
    (void) arg;
    mlt_filter f = mlt_filter_new();
    if (!f)
        return NULL;
    int kind = 0;
    while (kind < RE_FX - 1 && strcmp(id, re_fx_services[kind]))
        kind++;
    mlt_properties_set_int(MLT_FILTER_PROPERTIES(f), "_reeledit_fx", kind);
    f->process = process;
    return f;
}

void re_fx_register(void)
{
    mlt_repository r = mlt_factory_repository();
    if (!r)
        return;
    for (int k = 0; k < RE_FX; k++)
        mlt_repository_register(r, mlt_service_filter_type, re_fx_services[k], (mlt_register_callback) fx_init);
}
