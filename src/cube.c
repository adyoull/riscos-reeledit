/* cube.c - colour LUTs (project.h): a ".cube" file's colours put on a
 * clip's picture, as the "avfilter.lut3d" filter (FFmpeg's lut3d, as
 * Shotcut's "LUT (3D)" puts it: av.file the file), registered over MLT's.
 *
 * A .cube file (Adobe's and Resolve's form, as film looks and camera
 * conversions come): a 3D table, LUT_3D_SIZE N then N^3 lines "r g b"
 * (red changing fastest), or a 1D one (LUT_1D_SIZE N, a curve for each of
 * red, green and blue), DOMAIN_MIN and DOMAIN_MAX (0 0 0 and 1 1 1 if not
 * given), TITLE and # lines ignored.
 *
 * FFmpeg's would turn each picture into RGB and back. This one works in
 * yuv420p, where the picture is (whatever form is asked for: MLT converts
 * it after): once, when the file is read, a table from YUV to YUV is made
 * (33 x 33 x 33 points, 8 apart: each point's colour into RGB, through the
 * file's table, back into YUV, by the project's colour space, BT.601 or
 * BT.709, video range); then each pixel's luma is looked up between its 8
 * nearest points (trilinear), and each 2x2's chroma at their mean luma.
 * "reeledit_strength" (0..100, Shotcut doesn't know it: all of it) mixes
 * it with the picture as it was.
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project.h"
#include "slices.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define G 33           /* the YUV table's points on each side: 0, 8, .. 256 */
#define MOST_3D 65     /* (a bigger 3D table refused: memory) */
#define MOST_1D 65536

typedef struct
{
    int n, is_1d;      /* points on a side (3D), or in each curve (1D) */
    float *rgb;        /* n^3 * 3 (red fastest), or n * 3 */
    float lo[3], hi[3];
} cube;

static void cube_free(cube *c)
{
    free(c->rgb);
    c->rgb = NULL;
}

/* Read: 0, or -1 (not one: *why says what) */
static int cube_read(const char *file, cube *c, const char **why)
{
    memset(c, 0, sizeof(*c));
    for (int k = 0; k < 3; k++)
        c->hi[k] = 1;
    FILE *f = file && *file ? fopen(file, "r") : NULL;
    *why = "it can't be read";
    if (!f)
        return -1;
    char line[256];
    int got = 0, want = 0;
    *why = "it isn't a .cube LUT";
    while (fgets(line, sizeof(line), f)) {
        char *s = line;
        while (isspace((unsigned char) *s))
            s++;
        if (!*s || *s == '#')
            continue;
        if (!strncmp(s, "TITLE", 5))
            continue;
        int n;
        float a, b, d;
        if (sscanf(s, "LUT_3D_SIZE %d", &n) == 1 || sscanf(s, "LUT_1D_SIZE %d", &n) == 1) {
            int one = s[4] == '1';
            if (c->rgb || n < 2 || n > (one ? MOST_1D : MOST_3D)) {
                *why = "its table is too big";
                break;
            }
            c->n = n;
            c->is_1d = one;
            want = one ? n : n * n * n;
            c->rgb = malloc(sizeof(float) * 3 * (size_t) want);
            if (!c->rgb) {
                *why = "there isn't enough memory for it";
                break;
            }
            continue;
        }
        if (sscanf(s, "DOMAIN_MIN %f %f %f", &a, &b, &d) == 3) {
            c->lo[0] = a, c->lo[1] = b, c->lo[2] = d;
            continue;
        }
        if (sscanf(s, "DOMAIN_MAX %f %f %f", &a, &b, &d) == 3) {
            c->hi[0] = a, c->hi[1] = b, c->hi[2] = d;
            continue;
        }
        if (sscanf(s, "LUT_3D_INPUT_RANGE %f %f", &a, &b) == 2 || sscanf(s, "LUT_1D_INPUT_RANGE %f %f", &a, &b) == 2) {
            for (int k = 0; k < 3; k++)
                c->lo[k] = a, c->hi[k] = b;
            continue;
        }
        if (isalpha((unsigned char) *s))
            continue; /* (another keyword) */
        if (!c->rgb || got >= want || sscanf(s, "%f %f %f", &a, &b, &d) != 3)
            break;
        c->rgb[got * 3] = a, c->rgb[got * 3 + 1] = b, c->rgb[got * 3 + 2] = d;
        got++;
    }
    fclose(f);
    for (int k = 0; k < 3; k++)
        if (!(c->hi[k] > c->lo[k]))
            got = -1;
    if (!c->rgb || got != want) {
        cube_free(c);
        return -1;
    }
    return 0;
}

int re_cube_check(const char *file, const char **why)
{
    cube c;
    const char *w;
    int r = cube_read(file, &c, &w);
    cube_free(&c);
    if (why)
        *why = r ? w : NULL;
    return r;
}

/* An RGB colour (0..1) through the table */
static void cube_apply(const cube *c, const double *in, double *out)
{
    double x[3];
    for (int k = 0; k < 3; k++) {
        double v = (in[k] - c->lo[k]) / (c->hi[k] - c->lo[k]) * (c->n - 1);
        x[k] = v < 0 ? 0 : v > c->n - 1 ? c->n - 1 : v;
    }
    if (c->is_1d) { /* (each its own curve) */
        for (int k = 0; k < 3; k++) {
            int i = (int) x[k];
            i = i > c->n - 2 ? c->n - 2 : i;
            double f = x[k] - i;
            out[k] = c->rgb[i * 3 + k] * (1 - f) + c->rgb[(i + 1) * 3 + k] * f;
        }
        return;
    }
    int i[3];
    double f[3];
    for (int k = 0; k < 3; k++) {
        i[k] = (int) x[k];
        i[k] = i[k] > c->n - 2 ? c->n - 2 : i[k];
        f[k] = x[k] - i[k];
    }
    int n = c->n;
    for (int k = 0; k < 3; k++) {
        double v = 0;
        for (int corner = 0; corner < 8; corner++) {
            int dr = corner & 1, dg = (corner >> 1) & 1, db = corner >> 2;
            double wgt = (dr ? f[0] : 1 - f[0]) * (dg ? f[1] : 1 - f[1]) * (db ? f[2] : 1 - f[2]);
            v += wgt * c->rgb[(((size_t) (i[2] + db) * n + (i[1] + dg)) * n + (i[0] + dr)) * 3 + k];
        }
        out[k] = v;
    }
}

static uint8_t clip8(double v)
{
    return (uint8_t) (v < 0 ? 0 : v > 255 ? 255 : (int) (v + 0.5));
}

/* The YUV table: G^3 points (Y, U, V each 0, 8, .. 256), YUV out */
static uint8_t *yuv_table(const cube *c, int bt709)
{
    uint8_t *t = malloc((size_t) G * G * G * 3);
    if (!t)
        return NULL;
    double kr = bt709 ? 0.2126 : 0.299, kb = bt709 ? 0.0722 : 0.114, kg = 1 - kr - kb;
    for (int y = 0; y < G; y++)
        for (int u = 0; u < G; u++)
            for (int v = 0; v < G; v++) {
                double Y = (y * 8 - 16) / 219.0, Pb = (u * 8 - 128) / 224.0, Pr = (v * 8 - 128) / 224.0;
                double rgb[3], out[3];
                rgb[0] = Y + 2 * (1 - kr) * Pr;
                rgb[2] = Y + 2 * (1 - kb) * Pb;
                rgb[1] = (Y - kr * rgb[0] - kb * rgb[2]) / kg;
                for (int k = 0; k < 3; k++)
                    rgb[k] = rgb[k] < 0 ? 0 : rgb[k] > 1 ? 1 : rgb[k];
                cube_apply(c, rgb, out);
                double Yo = kr * out[0] + kg * out[1] + kb * out[2];
                uint8_t *o = t + (((size_t) y * G + u) * G + v) * 3;
                o[0] = clip8(16 + 219 * Yo);
                o[1] = clip8(128 + 224 * (out[2] - Yo) / (2 * (1 - kb)));
                o[2] = clip8(128 + 224 * (out[0] - Yo) / (2 * (1 - kr)));
            }
    return t;
}

/* The table's channel k (0 Y, 1 U, 2 V) at (y, u, v), trilinear */
static inline int look(const uint8_t *t, int y, int u, int v, int k)
{
    int iy = y >> 3, iu = u >> 3, iv = v >> 3, fy = y & 7, fu = u & 7, fv = v & 7;
    const uint8_t *p = t + (((size_t) iy * G + iu) * G + iv) * 3 + k;
    const int sv = 3, su = G * 3, sy = G * G * 3;
    int a = (p[0] * (8 - fv) + p[sv] * fv) * (8 - fu) + (p[su] * (8 - fv) + p[su + sv] * fv) * fu;
    p += sy;
    int b = (p[0] * (8 - fv) + p[sv] * fv) * (8 - fu) + (p[su] * (8 - fv) + p[su + sv] * fv) * fu;
    return (a * (8 - fy) + b * fy + 256) >> 9;
}

struct cube_rows
{
    const uint8_t *table;
    uint8_t *img;
    int w, h, a;
};

/* (chroma rows c0 .. c0 + n - 1 and their luma rows: bands of them, slices.h) */
static void cube_rows(void *ctx, int c0, int n)
{
    const struct cube_rows *c = ctx;
    const uint8_t *table = c->table;
    int w = c->w, h = c->h, a = c->a;
    uint8_t *Y = c->img, *U = c->img + w * h, *V = U + (w / 2) * (h / 2);
    for (int cy = c0; cy < c0 + n; cy++)
        for (int cx = 0; cx < w / 2; cx++) {
            uint8_t *u = U + cy * (w / 2) + cx, *v = V + cy * (w / 2) + cx;
            uint8_t *y0 = Y + (size_t) (cy * 2) * w + cx * 2, *y1 = y0 + w;
            int sum = y0[0] + y0[1] + y1[0] + y1[1];
            uint8_t *ys[4] = {y0, y0 + 1, y1, y1 + 1};
            for (int k = 0; k < 4; k++) {
                int t = look(table, *ys[k], *u, *v, 0);
                *ys[k] = (uint8_t) (*ys[k] + (((t - *ys[k]) * a) >> 8));
            }
            int my = (sum + 2) >> 2, tu = look(table, my, *u, *v, 1), tv = look(table, my, *u, *v, 2);
            *u = (uint8_t) (*u + (((tu - *u) * a) >> 8));
            *v = (uint8_t) (*v + (((tv - *v) * a) >> 8));
        }
}

void re_cube_yuv420p(const uint8_t *table, uint8_t *img, int w, int h, int strength)
{
    int s = strength < 0 ? 0 : strength > 100 ? 100 : strength;
    struct cube_rows c = {table, img, w, h, s * 256 / 100 /* (of 256) */};
    re_slices(h / 2, cube_rows, &c);
}

uint8_t *re_cube_table(const char *file, int bt709)
{
    cube c;
    const char *why;
    if (cube_read(file, &c, &why))
        return NULL;
    uint8_t *t = yuv_table(&c, bt709);
    cube_free(&c);
    return t;
}

/* ---- the filter ---- */

typedef struct
{
    char *file;      /* the table's (NULL: none read) */
    int bt709;
    uint8_t *table;  /* (NULL: the file wouldn't read) */
} lut_state;

static void state_close(void *p)
{
    lut_state *s = p;
    if (s) {
        free(s->file);
        free(s->table);
        free(s);
    }
}

static int get_image(mlt_frame frame, uint8_t **image, mlt_image_format *format, int *width, int *height,
                     int writable)
{
    mlt_filter filter = mlt_frame_pop_service(frame);
    mlt_properties fp = MLT_FILTER_PROPERTIES(filter);
    mlt_profile profile = mlt_service_profile(MLT_FILTER_SERVICE(filter));
    *format = mlt_image_yuv420p; /* (MLT makes another form asked for from it) */
    int err = mlt_frame_get_image(frame, image, format, width, height, 0);
    if (err || !*image || *format != mlt_image_yuv420p || *width < 2 || *height < 2)
        return err;
    mlt_service_lock(MLT_FILTER_SERVICE(filter));
    lut_state *s = mlt_properties_get_data(fp, "_reeledit_lut3d", NULL);
    if (!s && (s = calloc(1, sizeof(*s))))
        mlt_properties_set_data(fp, "_reeledit_lut3d", s, 0, state_close, NULL);
    const char *file = mlt_properties_get(fp, "av.file");
    int bt709 = profile && profile->colorspace == 709;
    if (s && file && (!s->file || strcmp(s->file, file) || s->bt709 != bt709)) {
        free(s->file);
        free(s->table);
        s->file = strdup(file);
        s->bt709 = bt709;
        s->table = re_cube_table(file, bt709);
        if (!s->table)
            mlt_log_warning(MLT_FILTER_SERVICE(filter), "LUT %s couldn't be read\n", file);
    }
    const char *st = mlt_properties_get(fp, "reeledit_strength");
    int strength = st ? atoi(st) : 100;
    if (s && s->table && file && strength > 0) { /* (on a copy: the picture below may be kept, a still's) */
        int w = *width, h = *height, size = w * h + (w / 2) * (h / 2) * 2;
        uint8_t *out = mlt_pool_alloc(size);
        if (out) {
            memcpy(out, *image, (size_t) size);
            re_cube_yuv420p(s->table, out, w, h, strength);
            mlt_frame_set_image(frame, out, size, mlt_pool_release);
            *image = out;
        }
    }
    mlt_service_unlock(MLT_FILTER_SERVICE(filter));
    return 0;
}

static mlt_frame process(mlt_filter filter, mlt_frame frame)
{
    mlt_frame_push_service(frame, filter);
    mlt_frame_push_get_image(frame, get_image);
    return frame;
}

static mlt_filter lut3d_init(mlt_profile profile, mlt_service_type type, const char *id, char *arg)
{
    (void) profile;
    (void) type;
    (void) id;
    mlt_filter f = mlt_filter_new();
    if (f) {
        f->process = process;
        if (arg)
            mlt_properties_set(MLT_FILTER_PROPERTIES(f), "av.file", arg);
        mlt_properties_set_int(MLT_FILTER_PROPERTIES(f), "_reeledit_lut3d_ours", 1);
    }
    return f;
}

void re_cube_register(void)
{
    mlt_repository r = mlt_factory_repository();
    if (r) /* (over the avformat module's) */
        mlt_repository_register(r, mlt_service_filter_type, "avfilter.lut3d", (mlt_register_callback) lut3d_init);
}
