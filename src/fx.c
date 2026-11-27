/* fx.c - more of effect.c's special effects: ReelEdit's own picture
 * filters, each working on the picture in yuv420p (whatever form is asked
 * for: mlt_frame_get_image turns it into that afterwards).
 *   reeledit_blur      softened: a box blur three times over (near a
 *                      Gaussian), its radius 1/120 of the picture's height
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

#include <stdlib.h>
#include <string.h>

const char *const re_fx_services[RE_FX] = {"reeledit_blur", "reeledit_sharpen", "reeledit_vignette",
                                           "reeledit_mirror", "reeledit_border"};

/* One pass of a box blur of radius r along rows (step 1) or columns
 * (step = stride) of a w x h plane, from src to dst */
static void box_pass(const uint8_t *src, uint8_t *dst, int w, int h, int r, int along_rows)
{
    int lines = along_rows ? h : w, n = along_rows ? w : h;
    int step = along_rows ? 1 : w, next = along_rows ? w : 1;
    int div = 2 * r + 1;
    for (int l = 0; l < lines; l++) {
        const uint8_t *s = src + (size_t) l * next;
        uint8_t *d = dst + (size_t) l * next;
        /* (the edge pixel stands in for what's past it) */
        int sum = s[0] * (r + 1);
        for (int k = 1; k <= r; k++)
            sum += s[(size_t) (k < n ? k : n - 1) * step];
        for (int i = 0; i < n; i++) {
            d[(size_t) i * step] = (uint8_t) ((sum + div / 2) / div);
            int out = i - r, in = i + r + 1;
            sum += s[(size_t) (in < n ? in : n - 1) * step] - s[(size_t) (out > 0 ? out : 0) * step];
        }
    }
}

/* A plane blurred in place, times passes, with a scratch of its size */
static void blur_plane(uint8_t *p, uint8_t *tmp, int w, int h, int r, int passes)
{
    if (r < 1 || w < 1 || h < 1)
        return;
    for (int k = 0; k < passes; k++) {
        box_pass(p, tmp, w, h, r, 1);
        box_pass(tmp, p, w, h, r, 0);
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
        uint8_t *tmp = malloc((size_t) w * h);
        if (!tmp)
            return;
        int r = (int) (h / 120.0 * amount + 0.5);
        r = r < 1 ? 1 : r;
        blur_plane(y, tmp, w, h, r, 3);
        blur_plane(u, tmp, cw, ch, (r + 1) / 2, 3);
        blur_plane(v, tmp, cw, ch, (r + 1) / 2, 3);
        free(tmp);
    } else if (kind == RE_FX_SHARPEN) {
        uint8_t *soft = malloc((size_t) w * h * 2);
        if (!soft)
            return;
        memcpy(soft, y, (size_t) w * h);
        blur_plane(soft, soft + (size_t) w * h, w, h, 1, 1);
        int a = (int) (amount * 256);
        for (size_t i = 0; i < (size_t) w * h; i++)
            y[i] = (uint8_t) clampi(y[i] + (((y[i] - soft[i]) * a) >> 8), 16, 235);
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
        for (int j = 0; j < h; j++) {
            uint8_t *row = y + (size_t) j * w;
            for (int i = 0; i < w; i++) {
                int d = dx[i] + dy[j];
                row[i] = (uint8_t) (16 + (((row[i] - 16) * f[d > 1024 ? 1024 : d]) >> 8));
            }
        }
        for (int j = 0; j < ch; j++) {
            for (int i = 0; i < cw; i++) {
                int d = dx[i * 2 < w ? i * 2 : w - 1] + dy[j * 2 < h ? j * 2 : h - 1];
                int k = f[d > 1024 ? 1024 : d];
                size_t at = (size_t) j * cw + i;
                u[at] = (uint8_t) (128 + (((u[at] - 128) * k) >> 8));
                v[at] = (uint8_t) (128 + (((v[at] - 128) * k) >> 8));
            }
        }
        free(dx);
    } else if (kind == RE_FX_MIRROR) {
        uint8_t *planes[3] = {y, u, v};
        int ws[3] = {w, cw, cw}, hs[3] = {h, ch, ch};
        for (int k = 0; k < 3; k++)
            for (int j = 0; j < hs[k]; j++) {
                uint8_t *row = planes[k] + (size_t) j * ws[k];
                for (int a = 0, b = ws[k] - 1; a < b; a++, b--) {
                    uint8_t t = row[a];
                    row[a] = row[b];
                    row[b] = t;
                }
            }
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
