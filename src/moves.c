/* moves.c - transitions that move (project.h's re_wipes from
 * RE_WIPE_PUSH): the next clip pushing the last one out, sliding in over
 * it, zooming up from the middle; or a dip through black or white.
 *
 * A dissolve's luma transition (dissolve.c) with "reeledit_move" set: MLT's
 * luma is registered over here (luma_init), and does what it always did
 * unless that's set, when this does the picture instead, in yuv420p, from
 * the two clips' pictures at the size asked for. "invert" (the wipes'
 * reverse) sends a push or slide the other way. Shotcut doesn't know
 * reeledit_move: it shows a dissolve.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project.h"
#include "slices.h"

#include <math.h>
#include <string.h>

extern mlt_transition transition_luma_init(mlt_profile profile, mlt_service_type type, const char *id, void *arg);

static mlt_frame (*luma_process)(mlt_transition, mlt_frame, mlt_frame);

const char *const re_moves[RE_MOVES] = {"push", "slide", "zoom", "black", "white"};

/* Row y of one plane (w x h) of the result at progress t (0..1): kind, from a and b; black: what a dip goes
   through */
static void plane_row(uint8_t *out, const uint8_t *a, const uint8_t *b, int w, int h, int kind, double t, int rev,
                      int black, int y)
{
    const uint8_t *ra = a + (size_t) y * w;
    uint8_t *o = out + (size_t) y * w;
    if (kind == 3 || kind == 4) { /* a dip: a to the colour, then the colour to b */
        const uint8_t *src = (t < 0.5 ? a : b) + (size_t) y * w;
        int k = (int) lround((t < 0.5 ? 1 - 2 * t : 2 * t - 1) * 256);
        for (int i = 0; i < w; i++)
            o[i] = (uint8_t) (black + (((src[i] - black) * k) >> 8));
        return;
    }
    if (kind == 2) { /* zoom: b from nothing to the whole frame, from the middle, over a */
        double s = t < 0.001 ? 0.001 : t;
        int x0 = (int) lround(w * (1 - s) / 2), x1 = w - x0, y0 = (int) lround(h * (1 - s) / 2), y1 = h - y0;
        if (y < y0 || y >= y1) {
            memcpy(o, ra, (size_t) w);
            return;
        }
        int sy = (int) ((y - y0 + 0.5) / s);
        sy = sy >= h ? h - 1 : sy;
        const uint8_t *rb = b + (size_t) sy * w;
        for (int x = 0; x < w; x++) {
            if (x < x0 || x >= x1) {
                o[x] = ra[x];
                continue;
            }
            int sx = (int) ((x - x0 + 0.5) / s);
            o[x] = rb[sx >= w ? w - 1 : sx];
        }
        return;
    }
    /* push and slide: b in from the right (rev: from the left); a pushed out, or (slide) staying under */
    int d = (int) lround(w * t); /* (how far in b is) */
    const uint8_t *rb = b + (size_t) y * w;
    for (int x = 0; x < w; x++) {
        int bx = rev ? x + w - d : x - (w - d); /* (b's column here, if it's in) */
        if (bx >= 0 && bx < w)
            o[x] = rb[bx];
        else
            o[x] = kind == 1 ? ra[x] : ra[rev ? x - d : x + d];
    }
}

/* The whole picture in bands of luma rows (slices.h), each with the chroma rows of its even rows */
struct move_rows
{
    uint8_t *out;
    const uint8_t *a, *b;
    int w, h, kind, rev, black;
    double t;
};

static void move_rows(void *ctx, int y0, int n)
{
    const struct move_rows *c = ctx;
    int w = c->w, h = c->h, cw = w / 2, ch = h / 2;
    for (int y = y0; y < y0 + n; y++) {
        plane_row(c->out, c->a, c->b, w, h, c->kind, c->t, c->rev, c->black, y);
        if (y & 1 || y / 2 >= ch)
            continue;
        for (int p = 0; p < 2; p++) {
            size_t off = (size_t) w * h + (size_t) p * cw * ch;
            plane_row(c->out + off, c->a + off, c->b + off, cw, ch, c->kind, c->t, c->rev, 128, y / 2);
        }
    }
}

static int get_image(mlt_frame a, uint8_t **image, mlt_image_format *format, int *width, int *height,
                     int writable)
{
    (void) writable;
    mlt_frame b = mlt_frame_pop_frame(a);
    mlt_transition tr = mlt_frame_pop_service(a);
    mlt_properties tp = MLT_TRANSITION_PROPERTIES(tr);
    const char *move = mlt_properties_get(tp, "reeledit_move");
    int kind = 0, rev = mlt_properties_get_int(tp, "invert");
    for (int i = 0; move && i < RE_MOVES; i++)
        if (!strcmp(move, re_moves[i]))
            kind = i;
    double t = mlt_transition_get_progress(tr, a);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    mlt_profile pr = mlt_service_profile(MLT_TRANSITION_SERVICE(tr));
    int w = *width > 0 ? *width : pr->width, h = *height > 0 ? *height : pr->height;
    w &= ~1;
    h &= ~1;
    uint8_t *ia = NULL, *ib = NULL;
    mlt_image_format fa = mlt_image_yuv420p, fb = mlt_image_yuv420p;
    int wa = w, ha = h, wb = w, hb = h;
    int err = mlt_frame_get_image(a, &ia, &fa, &wa, &ha, 0);
    if (!err)
        err = mlt_frame_get_image(b, &ib, &fb, &wb, &hb, 0);
    if (err || !ia || !ib || fa != mlt_image_yuv420p || fb != mlt_image_yuv420p || wa != w || ha != h || wb != w
        || hb != h) { /* (not as asked: the nearer clip's, as it came) */
        if (t >= 0.5 && ib) {
            *image = ib, *format = fb, *width = wb, *height = hb;
        } else {
            mlt_frame_get_image(a, image, format, width, height, 0);
        }
        return 0;
    }
    int size = w * h + (w / 2) * (h / 2) * 2;
    uint8_t *out = mlt_pool_alloc(size);
    if (!out)
        return 1;
    int white = kind == 4;
    struct move_rows c = {out, ia, ib, w, h, kind, rev, white ? 235 : 16, t};
    re_slices(h, move_rows, &c);
    mlt_frame_set_image(a, out, size, mlt_pool_release);
    mlt_frame_set_alpha(a, NULL, 0, NULL);
    *image = out;
    *format = mlt_image_yuv420p;
    *width = w;
    *height = h;
    return 0;
}

static mlt_frame process(mlt_transition tr, mlt_frame a, mlt_frame b)
{
    const char *move = mlt_properties_get(MLT_TRANSITION_PROPERTIES(tr), "reeledit_move");
    if (!move || !*move)
        return luma_process(tr, a, b); /* (MLT's luma: a dissolve, a wipe) */
    mlt_frame_push_service(a, tr);
    mlt_frame_push_frame(a, b);
    mlt_frame_push_get_image(a, get_image);
    return a;
}

static mlt_transition luma_init(mlt_profile profile, mlt_service_type type, const char *id, void *arg)
{
    mlt_transition t = transition_luma_init(profile, type, id, arg);
    if (t) {
        luma_process = t->process;
        t->process = process;
    }
    return t;
}

void re_moves_register(void)
{
    mlt_repository r = mlt_factory_repository();
    if (r) /* (over the core module's: it still does the dissolves and wipes) */
        mlt_repository_register(r, mlt_service_transition_type, "luma", (mlt_register_callback) luma_init);
}
