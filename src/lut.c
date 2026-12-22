/* lut.c - "avfilter.lutyuv" for this build: colour.c's tables made here.
 *
 * A clip's colour (colour.c) is FFmpeg's lutyuv filter, through MLT's
 * avformat module, so Shotcut opens it. Each time its graph is made (a
 * clip's first picture, a setting changed) FFmpeg 5.1's lutyuv works its
 * expressions out for all 65536 values of each of its tables, 8-bit or not:
 * about 400 ms on the testbed, a stall at the cut into a coloured clip and
 * at each step of a slider; and every picture was copied into an AVFrame
 * and back.
 *
 * Registered over MLT's, this one knows colour.c's own expressions (the
 * numbers in them read back), makes the three 256-entry tables from them
 * as lutyuv would (the same sums in doubles, then (int) and clipped to
 * 0..255), and looks the picture up in them where it is (yuv420p, or
 * yuv422). Any other expression (a project from Shotcut): MLT's own
 * avfilter.lutyuv does it (filter_avfilter_init, given its properties).
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project.h"
#include "slices.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* (the avformat module's: the filter for any "avfilter.NAME") */
extern mlt_filter filter_avfilter_init(mlt_profile, mlt_service_type, const char *, char *);

#define LUT_Y "clip(16+219*((pow(clip((val-16)/219,0,1),%lf)-0.5)*%lf+0.5+%lf),0,255)%n"
#define LUT_U "clip(128+(val-128)*%lf-(%lf),0,255)%n"
#define LUT_V "clip(128+(val-128)*%lf+(%lf),0,255)%n"

typedef struct
{
    char *y, *u, *v;     /* the expressions the tables were made from */
    int ours;            /* colour.c's: the tables below; else MLT's filter */
    uint8_t t[3][256];
    re_colour kc;        /* with keyframes: the colour kt was made for */
    int kmade;
    uint8_t kt[3][256];
} lut_state;

static double clipd(double x, double lo, double hi)
{
    return x < lo ? lo : x > hi ? hi : x;
}

static uint8_t entry(double res)
{
    int v = (int) res;
    return (uint8_t) (v < 0 ? 0 : v > 255 ? 255 : v);
}

/* The tables for colour.c's expressions: 0, or -1 (not colour.c's) */
int re_lut_tables(const char *y, const char *u, const char *v, uint8_t t[3][256])
{
    double g, k, b, s, w, s2, w2;
    int n = -1;
    if (!y || !u || !v || sscanf(y, LUT_Y, &g, &k, &b, &n) != 3 || n < 0 || y[n])
        return -1;
    n = -1;
    if (sscanf(u, LUT_U, &s, &w, &n) != 2 || n < 0 || u[n])
        return -1;
    n = -1;
    if (sscanf(v, LUT_V, &s2, &w2, &n) != 2 || n < 0 || v[n])
        return -1;
    for (int val = 0; val < 256; val++) {
        double x = val;
        t[0][val] = entry(clipd(16 + 219 * ((pow(clipd((x - 16) / 219, 0, 1), g) - 0.5) * k + 0.5 + b), 0, 255));
        t[1][val] = entry(clipd(128 + (x - 128) * s - (w), 0, 255));
        t[2][val] = entry(clipd(128 + (x - 128) * s2 + (w2), 0, 255));
    }
    return 0;
}

void re_colour_tables(const re_colour *c, uint8_t t[3][256])
{
    /* (colour.c's expressions' numbers, as it writes them) */
    double g = pow(2.0, -c->midtones / 100.0), k = c->contrast / 100.0, b = c->brightness / 200.0;
    double s = c->saturation / 100.0, w = c->warmth * 0.2;
    for (int val = 0; val < 256; val++) {
        double x = val;
        t[0][val] = entry(clipd(16 + 219 * ((pow(clipd((x - 16) / 219, 0, 1), g) - 0.5) * k + 0.5 + b), 0, 255));
        t[1][val] = entry(clipd(128 + (x - 128) * s - (w), 0, 255));
        t[2][val] = entry(clipd(128 + (x - 128) * s + (w), 0, 255));
    }
}

int re_ckeys_at(const char *keys, int frame, re_colour *out)
{
    int pf = 0, have = 0;
    re_colour pc;
    for (const char *s = keys; s && *s;) {
        int f, v[5], n = 0;
        if (sscanf(s, "%d:%d,%d,%d,%d,%d%n", &f, &v[0], &v[1], &v[2], &v[3], &v[4], &n) != 6 || n <= 0)
            break;
        re_colour c = {v[0], v[1], v[2], v[3], v[4]};
        if (f >= frame) {
            if (!have || f == frame || f == pf) {
                *out = c;
            } else { /* (between two keys: straight from one to the other) */
                double a = (double) (frame - pf) / (f - pf);
                int *o = &out->brightness;
                const int *x = &pc.brightness, *y = &c.brightness;
                for (int k = 0; k < 5; k++)
                    o[k] = (int) lround(x[k] + (y[k] - x[k]) * a);
            }
            return 0;
        }
        pf = f, pc = c, have = 1;
        s += n;
        if (*s == ';')
            s++;
    }
    if (!have)
        return -1;
    *out = pc; /* (after the last) */
    return 0;
}

static int same(const char *a, const char *b)
{
    return a && b ? !strcmp(a, b) : a == b;
}

static void state_free(lut_state *st)
{
    if (!st)
        return;
    free(st->y);
    free(st->u);
    free(st->v);
    free(st);
}

static char *dup(const char *s)
{
    return s ? strdup(s) : NULL;
}

/* The tables (made again if the expressions changed): 1 ours, 0 not */
static int tables(mlt_filter filter, lut_state *st)
{
    mlt_properties fp = MLT_FILTER_PROPERTIES(filter);
    const char *y = mlt_properties_get(fp, "av.y"), *u = mlt_properties_get(fp, "av.u"),
               *v = mlt_properties_get(fp, "av.v");
    if (!(same(y, st->y) && same(u, st->u) && same(v, st->v) && (st->y || st->u || st->v))) {
        free(st->y);
        free(st->u);
        free(st->v);
        st->y = dup(y);
        st->u = dup(u);
        st->v = dup(v);
        st->ours = !re_lut_tables(y, u, v, st->t);
    }
    return st->ours;
}

struct look_s
{
    uint8_t *p;
    int w;
    const uint8_t *t;
};

/* (rows y0 .. y0 + n - 1 of a plane w wide: bands of them, slices.h) */
static void look_rows(void *ctx, int y0, int n)
{
    const struct look_s *l = ctx;
    uint8_t *p = l->p + (size_t) y0 * l->w;
    for (size_t i = 0; i < (size_t) n * l->w; i++)
        p[i] = l->t[p[i]];
}

static void look_up(uint8_t *p, int w, int h, const uint8_t *t)
{
    struct look_s l = {p, w, t};
    re_slices(h, look_rows, &l);
}

static int get_image(mlt_frame frame, uint8_t **image, mlt_image_format *format, int *width, int *height,
                     int writable)
{
    mlt_filter filter = mlt_frame_pop_service(frame);
    lut_state *st = mlt_properties_get_data(MLT_FILTER_PROPERTIES(filter), "_lut", NULL);
    (void) writable;
    if (*format != mlt_image_yuv420p && *format != mlt_image_yuv422)
        *format = mlt_image_yuv420p;
    int err = mlt_frame_get_image(frame, image, format, width, height, 1);
    if (err || !*image || !st)
        return err;
    int w = *width, h = *height;
    mlt_service_lock(MLT_FILTER_SERVICE(filter));
    uint8_t(*t)[256] = st->t;
    const char *keys = mlt_properties_get(MLT_FILTER_PROPERTIES(filter), RE_CKEYS_PROPERTY);
    re_colour c;
    if (keys && *keys && !re_ckeys_at(keys, (int) mlt_frame_get_position(frame), &c)) { /* (keyframed: this frame's) */
        if (!st->kmade || memcmp(&c, &st->kc, sizeof(c))) {
            re_colour_tables(&c, st->kt);
            st->kc = c;
            st->kmade = 1;
        }
        t = st->kt;
    }
    if (*format == mlt_image_yuv420p) {
        uint8_t *u = *image + (size_t) w * h, *v = u + (size_t) (w / 2) * (h / 2);
        look_up(*image, w, h, t[0]);
        look_up(u, w / 2, h / 2, t[1]);
        look_up(v, w / 2, h / 2, t[2]);
    } else if (*format == mlt_image_yuv422) { /* (Y U Y V) */
        uint8_t *p = *image;
        for (size_t i = 0; i < (size_t) w * h / 2; i++, p += 4) {
            p[0] = t[0][p[0]];
            p[1] = t[1][p[1]];
            p[2] = t[0][p[2]];
            p[3] = t[2][p[3]];
        }
    }
    mlt_service_unlock(MLT_FILTER_SERVICE(filter));
    return 0;
}

/* MLT's own avfilter.lutyuv, given this one's properties */
static mlt_filter delegate(mlt_filter filter)
{
    mlt_properties fp = MLT_FILTER_PROPERTIES(filter);
    mlt_filter d = mlt_properties_get_data(fp, "_lut_avfilter", NULL);
    if (!d) {
        mlt_profile profile = mlt_service_profile(MLT_FILTER_SERVICE(filter));
        d = filter_avfilter_init(profile, mlt_service_filter_type, "avfilter.lutyuv", NULL);
        if (!d)
            return NULL;
        mlt_service_set_profile(MLT_FILTER_SERVICE(d), profile); /* (as MLT's factory does) */
        mlt_properties_set_data(fp, "_lut_avfilter", d, 0, (mlt_destructor) mlt_filter_close, NULL);
    }
    mlt_properties dp = MLT_FILTER_PROPERTIES(d);
    for (int i = 0; i < mlt_properties_count(fp); i++) {
        const char *name = mlt_properties_get_name(fp, i), *value = mlt_properties_get_value(fp, i);
        if (name && !strncmp(name, "av.", 3) && !same(value, mlt_properties_get(dp, name)))
            mlt_properties_set(dp, name, value);
    }
    if (mlt_filter_get_in(d) != mlt_filter_get_in(filter) || mlt_filter_get_out(d) != mlt_filter_get_out(filter))
        mlt_filter_set_in_and_out(d, mlt_filter_get_in(filter), mlt_filter_get_out(filter));
    return d;
}

static mlt_frame process(mlt_filter filter, mlt_frame frame)
{
    lut_state *st = mlt_properties_get_data(MLT_FILTER_PROPERTIES(filter), "_lut", NULL);
    if (!st)
        return frame;
    mlt_service_lock(MLT_FILTER_SERVICE(filter));
    int ours = tables(filter, st);
    mlt_service_unlock(MLT_FILTER_SERVICE(filter));
    if (!ours) {
        mlt_filter d = delegate(filter);
        return d ? mlt_filter_process(d, frame) : frame;
    }
    mlt_frame_push_service(frame, filter);
    mlt_frame_push_get_image(frame, get_image);
    return frame;
}

static mlt_filter lut_init(mlt_profile profile, mlt_service_type type, const char *id, char *arg)
{
    (void) profile;
    (void) type;
    (void) id;
    (void) arg;
    mlt_filter f = mlt_filter_new();
    lut_state *st = calloc(1, sizeof(lut_state));
    if (!f || !st) {
        free(st);
        mlt_filter_close(f);
        return NULL;
    }
    mlt_properties fp = MLT_FILTER_PROPERTIES(f);
    mlt_properties_set_data(fp, "_lut", st, 0, (mlt_destructor) state_free, NULL);
    mlt_properties_set_int(fp, "_reeledit_lut", 1); /* (ours, not the avformat module's) */
    f->process = process;
    return f;
}

void re_lut_register(void)
{
    mlt_repository r = mlt_factory_repository();
    if (r) /* (over the avformat module's) */
        mlt_repository_register(r, mlt_service_filter_type, "avfilter.lutyuv", (mlt_register_callback) lut_init);
}
