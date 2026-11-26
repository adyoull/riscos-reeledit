/* reframe.c - the "reeledit_framing" filter (project.h's
 * re_framing_register; framing.c puts it on a clip): a clip's picture
 * cropped and turned.
 *
 *   left, right, top, bottom   how much of each edge is cut off, % of the
 *                              picture's width or height (0..45)
 *   rotate                     degrees clockwise (-180..180)
 *
 * What's left after the crop, turned, is made as big as fits in the frame
 * (its shape kept: black beside or above it where it doesn't fill it), so a
 * cropped picture fills the frame again and a phone's video filmed on its
 * side, turned a quarter, is all there, upright.
 *
 * The picture below is asked for in yuv420p (the Viewer's and an
 * export's; MLT makes another form asked for, a saved frame's RGBA, from
 * it), bigger by as much as the crop takes away (no bigger than it is), so
 * the part kept is still sharp, and each output pixel looked up in it
 * (bilinear, a row at a time in fixed point).
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project.h"

#include <math.h>
#include <string.h>

/* One plane: destination pixel (u, v) is source point (X, Y), X = ax u +
   bx v + cx, Y = ay u + by v + cy (pixel centres at whole numbers), when
   that's within lo..hi (edges, source pixels); otherwise black */
typedef struct
{
    double ax, bx, cx, ay, by, cy;
    double lox, hix, loy, hiy;
} mapping;

static void map_plane(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh, const mapping *m,
                      uint8_t black)
{
    int kx0 = (int) floor(m->lox), kx1 = (int) ceil(m->hix) - 1; /* (the pixels kept) */
    int ky0 = (int) floor(m->loy), ky1 = (int) ceil(m->hiy) - 1;
    kx0 = kx0 < 0 ? 0 : kx0;
    ky0 = ky0 < 0 ? 0 : ky0;
    kx1 = kx1 > sw - 1 ? sw - 1 : kx1;
    ky1 = ky1 > sh - 1 ? sh - 1 : ky1;
    /* (fixed point, 16 bits of fraction, the bounds as sample points) */
    long lox = (long) ((m->lox - 0.5) * 65536), hix = (long) ((m->hix - 0.5) * 65536);
    long loy = (long) ((m->loy - 0.5) * 65536), hiy = (long) ((m->hiy - 0.5) * 65536);
    long dxu = (long) lround(m->ax * 65536), dyu = (long) lround(m->ay * 65536);
    for (int v = 0; v < dh; v++) {
        uint8_t *out = dst + (size_t) v * dw;
        long X = (long) lround((m->bx * v + m->cx) * 65536), Y = (long) lround((m->by * v + m->cy) * 65536);
        for (int u = 0; u < dw; u++, X += dxu, Y += dyu) {
            if (X < lox || X > hix || Y < loy || Y > hiy || kx1 < kx0 || ky1 < ky0) {
                out[u] = black;
                continue;
            }
            long xf = X >> 16, yf = Y >> 16; /* (floor: arithmetic shift) */
            int fx = (int) (X & 0xFFFF) >> 8, fy = (int) (Y & 0xFFFF) >> 8; /* (0..255) */
            int x0 = (int) xf, y0 = (int) yf, x1 = x0 + 1, y1 = y0 + 1;
            x0 = x0 < kx0 ? kx0 : x0 > kx1 ? kx1 : x0;
            x1 = x1 < kx0 ? kx0 : x1 > kx1 ? kx1 : x1;
            y0 = y0 < ky0 ? ky0 : y0 > ky1 ? ky1 : y0;
            y1 = y1 < ky0 ? ky0 : y1 > ky1 ? ky1 : y1;
            const uint8_t *r0 = src + (size_t) y0 * sw, *r1 = src + (size_t) y1 * sw;
            int top = r0[x0] * (256 - fx) + r0[x1] * fx, bottom = r1[x0] * (256 - fx) + r1[x1] * fx;
            out[u] = (uint8_t) ((top * (256 - fy) + bottom * fy + 32768) >> 16);
        }
    }
}

/* The mapping for a plane k times smaller than the luma (1 or 2): the crop
   (edges cx0..cx1, cy0..cy1 in luma pixels, its middle mx, my), turned by
   cos c, sin s, scaled by S, its middle at the frame's (w x h) */
static void mapping_of(mapping *m, int k, double cx0, double cy0, double cx1, double cy1, double c, double s,
                       double S, int w, int h)
{
    double mx = (cx0 + cx1) / 2, my = (cy0 + cy1) / 2;
    m->ax = c / S;
    m->bx = s / S;
    m->ay = -s / S;
    m->by = c / S;
    double du = k * 0.5 - w / 2.0, dv = k * 0.5 - h / 2.0; /* (pixel (0, 0)'s middle, from the frame's) */
    m->cx = (mx + (c * du + s * dv) / S) / k - 0.5;
    m->cy = (my + (-s * du + c * dv) / S) / k - 0.5;
    m->lox = cx0 / k;
    m->hix = cx1 / k;
    m->loy = cy0 / k;
    m->hiy = cy1 / k;
}

void re_framing_fit(int w, int h, const re_framing *f, double *bw, double *bh, double *scale)
{
    double kw = 1 - (f->left + f->right) / 100.0, kh = 1 - (f->top + f->bottom) / 100.0;
    double a = f->rotate * M_PI / 180, c = fabs(cos(a)), s = fabs(sin(a));
    double cw = w * kw, ch = h * kh;
    *bw = cw * c + ch * s;
    *bh = cw * s + ch * c;
    double sx = w / *bw, sy = h / *bh;
    *scale = sx < sy ? sx : sy;
}

static int get_image(mlt_frame frame, uint8_t **image, mlt_image_format *format, int *width, int *height,
                     int writable)
{
    mlt_filter filter = mlt_frame_pop_service(frame);
    mlt_properties fp = MLT_FILTER_PROPERTIES(filter);
    mlt_profile profile = mlt_service_profile(MLT_FILTER_SERVICE(filter));
    re_framing f;
    mlt_service_lock(MLT_FILTER_SERVICE(filter));
    f.left = mlt_properties_get_int(fp, "left");
    f.right = mlt_properties_get_int(fp, "right");
    f.top = mlt_properties_get_int(fp, "top");
    f.bottom = mlt_properties_get_int(fp, "bottom");
    f.rotate = mlt_properties_get_int(fp, "rotate");
    mlt_service_unlock(MLT_FILTER_SERVICE(filter));
    re_framing_clamp(&f);
    int w = *width > 0 ? *width : profile->width, h = *height > 0 ? *height : profile->height;
    if (re_framing_none(&f) || w < 4 || h < 4)
        return mlt_frame_get_image(frame, image, format, width, height, writable); /* (as it is) */
    /* the picture below, bigger by as much as the crop takes off (no bigger than it is, nor 4 times) */
    double kw = 1 - (f.left + f.right) / 100.0, kh = 1 - (f.top + f.bottom) / 100.0;
    double grow = 1 / (kw < kh ? kw : kh);
    mlt_producer orig = mlt_frame_get_original_producer(frame);
    mlt_producer parent = orig ? mlt_producer_cut_parent(orig) : NULL;
    int native = parent ? mlt_properties_get_int(MLT_PRODUCER_PROPERTIES(parent), "meta.media.width") : 0;
    int sw = (int) lround(w * grow);
    if (sw > native && native > w)
        sw = native;
    if (sw > native && native <= w)
        sw = w;
    sw &= ~1;
    int sh = (int) lround((double) sw * h / w) & ~1;
    mlt_properties frp = MLT_FRAME_PROPERTIES(frame);
    const char *interp = mlt_properties_get(frp, "consumer.rescale");
    if (interp && !strcmp(interp, "none")) /* (the engine's "as it comes": here, at the size asked for) */
        mlt_properties_set(frp, "consumer.rescale", "bilinear");
    mlt_image_format got = mlt_image_yuv420p;
    uint8_t *src = NULL;
    int gw = sw, gh = sh;
    int err = mlt_frame_get_image(frame, &src, &got, &gw, &gh, 0);
    if (err || !src)
        return err ? err : 1;
    if (got != mlt_image_yuv420p || gw < 4 || gh < 4) { /* (not as asked: as it came) */
        *image = src;
        *format = got;
        *width = gw;
        *height = gh;
        return 0;
    }
    int size = w * h + (w / 2) * (h / 2) * 2;
    uint8_t *out = mlt_pool_alloc(size);
    if (!out)
        return 1;
    /* the crop in the picture's pixels; its turned box's size in them, as the frame's: the scale */
    double cx0 = gw * f.left / 100.0, cx1 = gw * (1 - f.right / 100.0);
    double cy0 = gh * f.top / 100.0, cy1 = gh * (1 - f.bottom / 100.0);
    double bw, bh, S;
    re_framing_fit(gw, gh, &f, &bw, &bh, &S); /* (fits gw x gh: the frame is w x h, the same shape) */
    S *= (double) w / gw;
    double a = f.rotate * M_PI / 180, c = cos(a), s = sin(a);
    mapping m;
    mapping_of(&m, 1, cx0, cy0, cx1, cy1, c, s, S, w, h);
    map_plane(src, gw, gh, out, w, h, &m, 16);
    mapping_of(&m, 2, cx0, cy0, cx1, cy1, c, s, S, w, h);
    for (int p = 0; p < 2; p++)
        map_plane(src + gw * gh + p * (gw / 2) * (gh / 2), gw / 2, gh / 2, out + w * h + p * (w / 2) * (h / 2),
                  w / 2, h / 2, &m, 128);
    mlt_frame_set_image(frame, out, size, mlt_pool_release);
    mlt_frame_set_alpha(frame, NULL, 0, NULL);
    *image = out;
    *format = mlt_image_yuv420p;
    *width = w;
    *height = h;
    mlt_properties_set_int(frp, "width", w);
    mlt_properties_set_int(frp, "height", h);
    return 0;
}

static mlt_frame process(mlt_filter filter, mlt_frame frame)
{
    mlt_frame_push_service(frame, filter);
    mlt_frame_push_get_image(frame, get_image);
    return frame;
}

static mlt_filter framing_init(mlt_profile profile, mlt_service_type type, const char *id, char *arg)
{
    (void) profile;
    (void) type;
    (void) id;
    (void) arg;
    mlt_filter f = mlt_filter_new();
    if (f)
        f->process = process;
    return f;
}

void re_framing_clamp(re_framing *f)
{
    int *e[4] = {&f->left, &f->right, &f->top, &f->bottom};
    for (int i = 0; i < 4; i++)
        *e[i] = *e[i] < 0 ? 0 : *e[i] > RE_CROP_MAX ? RE_CROP_MAX : *e[i];
    while (f->rotate > 180)
        f->rotate -= 360;
    while (f->rotate < -180)
        f->rotate += 360;
    if (f->rotate == -180)
        f->rotate = 180;
}

int re_framing_none(const re_framing *f)
{
    return !f->left && !f->right && !f->top && !f->bottom && !f->rotate;
}

void re_framing_register(void)
{
    mlt_repository r = mlt_factory_repository();
    if (r)
        mlt_repository_register(r, mlt_service_filter_type, "reeledit_framing", (mlt_register_callback) framing_init);
}
