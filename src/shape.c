/* shape.c - the project's shape (project.h): its picture's size, chosen
 * from a list (widescreen, vertical for phones, square, ...) instead of
 * taken from the first clip.
 *
 * Chosen before any clip is added, the first clip still gives the frame
 * rate, the size being the one chosen. Chosen later, the profile's size
 * and display aspect change in place (square pixels); its frame rate never
 * does (every position in the project is in its frames). Clips of another
 * shape are fitted inside the frame with black around them, as MLT does
 * (Motion > Zoom, or crop, fills it). Saved with the project as its
 * profile; not undone (as Shotcut's Video Mode isn't).
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const re_shape re_shapes[RE_SHAPES] = {
    {"Widescreen 16:9, 1920x1080", 1920, 1080}, {"Widescreen 16:9, 1280x720", 1280, 720},
    {"Vertical 9:16, 1080x1920", 1080, 1920},   {"Vertical 9:16, 720x1280", 720, 1280},
    {"Square 1:1, 1080x1080", 1080, 1080},      {"Portrait 4:5, 1080x1350", 1080, 1350},
    {"Standard 4:3, 960x720", 960, 720},
};

static int gcd(int a, int b)
{
    while (b) {
        int t = a % b;
        a = b;
        b = t;
    }
    return a;
}

void rp_apply_shape(re_project *p)
{
    if (p->shape_w <= 0 || p->shape_h <= 0)
        return;
    mlt_profile pr = p->profile;
    int g = gcd(p->shape_w, p->shape_h);
    pr->width = p->shape_w;
    pr->height = p->shape_h;
    pr->sample_aspect_num = pr->sample_aspect_den = 1;
    pr->display_aspect_num = p->shape_w / g;
    pr->display_aspect_den = p->shape_h / g;
    pr->progressive = 1;
    char d[48];
    snprintf(d, sizeof(d), "ReelEdit %dx%d", p->shape_w, p->shape_h);
    free(pr->description);
    pr->description = strdup(d); /* (never NULL: MLT copies it) */
}

int re_project_set_shape(re_project *p, int w, int h)
{
    w &= ~1;
    h &= ~1;
    if (w <= 0 || h <= 0) { /* (the first clip's: only while there are none) */
        if (p->tractor || !p->shape_w)
            return 0;
        p->shape_w = p->shape_h = 0;
        p->profile->is_explicit = 0;
        return 1;
    }
    if (w < 16 || h < 16 || w > 4096 || h > 4096)
        return 0;
    if (p->profile->width == w && p->profile->height == h && p->shape_w == w && p->shape_h == h)
        return 0;
    p->shape_w = w;
    p->shape_h = h;
    if (p->tractor) { /* (now: the size only) */
        rp_apply_shape(p);
        p->state = ++p->next_state;
        p->changes++;
    }
    return 1;
}

int re_project_shape(re_project *p, int *w, int *h)
{
    *w = p->profile->width;
    *h = p->profile->height;
    for (int i = 0; i < RE_SHAPES; i++)
        if (re_shapes[i].w == *w && re_shapes[i].h == *h && (p->shape_w || p->tractor))
            return i;
    return -1;
}
