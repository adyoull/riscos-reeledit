/* ripple.c - ripple across all tracks (project.h): when an edit on V1
 * makes the film longer or shorter at some point, what's on the other
 * tracks after that point (overlays, titles, sounds, markers) moves with
 * it, so it stays with the pictures it was put against.
 *
 * Done for every edit, whatever it was, by comparing V1 before and after
 * (rp_ripple_mark before an edit, rp_ripple after it, from rp_changed): the
 * items the same at the start and at the end are kept; where the end's
 * unchanged items began is the point (at), and the change in length the
 * amount (delta). On each other track the items starting at or after the
 * point move by it; made shorter, by no more than the gap before them
 * (something in the way stays, and what's after it moves only as far as
 * there's room). Markers at or after the point move too.
 *
 * Off with re_project_set_ripple_all (the app has it on: Edit > Ripple all
 * tracks).
 *
 * Part of riscos-reeledit. GPL version 2 or later.
 */
#include "project_internal.h"

#include <stdlib.h>
#include <string.h>

/* V1 as it is: each item's parent (NULL: a gap), in and length */
static int signature(re_project *p, rp_sig **out)
{
    int n = p->v1 ? mlt_playlist_count(p->v1) : 0;
    rp_sig *s = calloc((size_t) n + 1, sizeof(rp_sig));
    if (!s)
        return -1;
    for (int i = 0; i < n; i++) {
        mlt_playlist_clip_info info;
        if (mlt_playlist_get_clip_info(p->v1, &info, i))
            continue;
        s[i].parent = mlt_playlist_is_blank(p->v1, i) ? NULL : (void *) mlt_producer_cut_parent(info.cut);
        s[i].cut = info.cut;
        s[i].in = info.frame_in;
        s[i].length = info.frame_count;
    }
    *out = s;
    return n;
}

static int same(const rp_sig *a, const rp_sig *b)
{
    return a->parent == b->parent && a->length == b->length && (!a->parent || (a->in == b->in && a->cut == b->cut));
}

void rp_ripple_forget(re_project *p)
{
    free(p->sig);
    p->sig = NULL;
    p->n_sig = -1;
}

void rp_ripple_mark(re_project *p)
{
    rp_ripple_forget(p);
    p->n_sig = signature(p, &p->sig);
}

/* One track's items from at moved by delta (shorter: by no more than there's room); 1 if any moved */
static int shift_track(mlt_playlist pl, int at, int delta)
{
    rp_slot *s;
    int n = pl ? rp_track_read(pl, &s) : -1;
    if (n <= 0) {
        if (n == 0)
            rp_track_free(s, 0);
        return 0;
    }
    int first = -1, before = 0;
    for (int i = 0; i < n; i++) {
        if (s[i].start >= at && first < 0)
            first = i;
        if (s[i].start < at && s[i].start + s[i].length > before)
            before = s[i].start + s[i].length;
    }
    int d = delta;
    if (first >= 0 && d < 0 && s[first].start + d < before) /* (no further than the gap before it) */
        d = before - s[first].start;
    if (first < 0 || d == 0) {
        rp_track_free(s, n);
        return 0;
    }
    for (int i = first; i < n; i++)
        s[i].start += d;
    rp_track_write(pl, s, n);
    return 1;
}

static void shift_markers(re_project *p, int at, int delta)
{
    int n = re_project_markers(p);
    re_marker *m = n > 0 ? malloc(sizeof(re_marker) * (size_t) n) : NULL;
    if (!m)
        return;
    for (int i = 0; i < n; i++)
        re_project_marker(p, i, &m[i]);
    int moved = 0;
    for (int i = 0; i < n; i++)
        if (m[i].frame >= at) {
            m[i].frame = m[i].frame + delta < 0 ? 0 : m[i].frame + delta;
            moved = 1;
        }
    if (moved)
        rp_markers_write(p, m, n);
    free(m);
}

void rp_ripple(re_project *p)
{
    if (!p->ripple_all || p->n_sig < 0 || !p->v1) {
        rp_ripple_mark(p);
        return;
    }
    rp_sig *now;
    int n = signature(p, &now), o = p->n_sig;
    if (n < 0)
        return;
    int a = 0, z = 0;
    while (a < n && a < o && same(&p->sig[a], &now[a]))
        a++;
    while (z < n - a && z < o - a && same(&p->sig[o - 1 - z], &now[n - 1 - z]))
        z++;
    int at = 0, old_len = 0, new_len = 0;
    for (int i = 0; i < o; i++) {
        if (i < o - z)
            at += p->sig[i].length;
        old_len += p->sig[i].length;
    }
    for (int i = 0; i < n; i++)
        new_len += now[i].length;
    free(now);
    int delta = new_len - old_len;
    if (delta && (a < o || a < n)) {
        p->rippling = 1;
        shift_track(p->v2, at, delta);
        shift_track(p->v3, at, delta);
        for (int k = 0; k < re_project_audio_tracks(p); k++)
            shift_track(rp_audio_track(p, k), at, delta);
        shift_markers(p, at, delta);
        p->rippling = 0;
    }
    rp_ripple_mark(p);
}

void re_project_set_ripple_all(re_project *p, int on)
{
    p->ripple_all = on != 0;
    rp_ripple_mark(p);
}

int re_project_ripple_all(re_project *p)
{
    return p->ripple_all;
}
